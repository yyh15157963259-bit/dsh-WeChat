import fs from 'node:fs';

const dayAt = now => new Date(now + 8*3600000).toISOString().slice(0,10);
export function outreachEligibility(rows, now, policy, entry = {}) {
  if (!rows.length) return 'no_history';
  const hour = new Date(now+8*3600000).getUTCHours();
  if (hour >= policy.quietStart || hour < policy.quietEnd) return 'quiet_hours';
  const latest = rows.at(-1), incoming = rows.findLast(row=>!row.outgoing);
  let optedOut=false;
  for(const row of rows.filter(r=>!r.outgoing)){
    if(/别主动|不要主动|别再找我|不要找我|停止主动|别打扰/.test(row.text))optedOut=true;
    if(/可以主动|恢复主动|欢迎找我/.test(row.text))optedOut=false;
  }
  if(optedOut)return 'recipient_opted_out';
  if (!incoming || now-incoming.timestamp*1000 > 7*86400000) return 'no_recent_contact';
  if (now-latest.timestamp*1000 < policy.idleMinutes*60000) return 'conversation_active';
  if(now-incoming.timestamp*1000<12*3600000&&/先不聊|我在忙|开会|勿扰|晚安/.test(incoming.text))return 'recipient_busy';
  if (entry.pending || entry.uncertain) return 'delivery_requires_review';
  if (now < (entry.nextDecisionAt??0)) return 'decision_cooldown';
  // 2026-10-30 主人原话：「意思是他不理你 你就不发吗」「怎么能这样」。
  // 旧逻辑：一次主动没被回复就永久闭嘴，等于把主动一起防没了。
  // 新逻辑：没回也只在 24 小时内让位，过了就能再开一次口；频率仍由每天上限兜住。
  const AWAIT_MS = 24 * 3600 * 1000;
  if (entry.lastAttempt && !rows.some(row=>!row.outgoing&&row.timestamp*1000>entry.lastAttempt)
    && now - entry.lastAttempt < AWAIT_MS) return 'awaiting_reply';
  if (entry.day === dayAt(now) && entry.count >= policy.maxPerFriendDay) return 'friend_daily_limit';
  return '';
}

// One bounded decision at a time, inside the already-running WeChat bridge.
// No separate agent wakeups, fixed phrases or replay of an uncertain send.
export class SocialOutreach {
  constructor({file, config, targets, historyFor, initiate, ready=()=>true, now=Date.now, random=Math.random, log=()=>{}}) {
    Object.assign(this,{file,config,targets,historyFor,initiate,ready,now,random,log});
    this.state=fs.existsSync(file)?JSON.parse(fs.readFileSync(file,'utf8')):{version:1,contacts:{},day:'',count:0};
    if(this.state.version!==1||!this.state.contacts)throw Error('OUTREACH_LEDGER_INVALID');
    this.busy=false;this.stopped=false;
    if(!this.state.nextDueAt)this.schedule();
  }
  save(){const temp=this.file+'.tmp';fs.writeFileSync(temp,JSON.stringify(this.state,null,2));fs.renameSync(temp,this.file);}
  schedule(){this.state.nextDueAt=this.now()+(this.config.minCheckMinutes+this.random()*(this.config.maxCheckMinutes-this.config.minCheckMinutes))*60000;this.save();}
  async tick(){
    if(this.busy||this.stopped||this.config.enabled!==true||this.now()<this.state.nextDueAt||!this.ready())return;
    this.busy=true;
    try{
      const now=this.now(),day=dayAt(now);
      if(this.state.day!==day){this.state.day=day;this.state.count=0;}
      if(this.state.count>=this.config.maxGlobalDay)return;
      const targets=[...this.targets()].map(String).sort();
      const offset=this.state.cursor??0;
      for(let i=0;i<targets.length;i++){
        const target=targets[(offset+i)%targets.length], rows=await this.historyFor(target);
        const entry=this.state.contacts[target]??{};
        if(outreachEligibility(rows,now,this.config,entry))continue;
        this.state.cursor=(offset+i+1)%Math.max(1,targets.length);
        // Reserve before model/send; a crash or unconfirmed send requires review.
        const previous=structuredClone(entry);
        this.state.contacts[target]={...entry,pending:true,lastAttempt:now,day,count:entry.day===day?entry.count:0};this.save();
        try{
          const result=await this.initiate(target,rows,'outreach-'+target+'-'+now);
          if(result?.sent){const e=this.state.contacts[target];e.pending=false;e.count++;e.lastSent=this.now();this.state.count++;}
          else this.state.contacts[target]={...previous,nextDecisionAt:now+this.config.idleMinutes*60000};
          this.log('[Outreach] decision '+(result?.sent?'delivered':'silent'));
        }catch(error){this.state.contacts[target].pending=false;this.state.contacts[target].uncertain=true;this.log('[Outreach] requires review '+error.message);}
        this.save();break;
      }
    }catch(error){this.log('[Outreach] '+error.message);}
    finally{this.busy=false;this.schedule();}
  }
  stop(){this.stopped=true;}
}
