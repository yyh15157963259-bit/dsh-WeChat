import fs from 'node:fs';
import path from 'node:path';

// Durable, bounded retries. A missing local download must never become a fake path.
export class DirectRelay {
  constructor({directory,token,fetchImpl=fetch,log=()=>{},now=Date.now,schedule=setTimeout,cancel=clearTimeout}){
    this.file=path.join(directory,'direct-relay-outbox.json');this.token=token;this.fetch=fetchImpl;this.log=log;this.now=now;this.schedule=schedule;this.cancel=cancel;
    this.items={};this.timers=new Map();this.active=new Set();this.stopped=false;
    if(fs.existsSync(this.file)){
      const saved=JSON.parse(fs.readFileSync(this.file,'utf8'));
      if(saved.version!==1||!saved.items||typeof saved.items!=='object')throw Error('INVALID_RELAY_OUTBOX');
      this.items=saved.items;
    }
  }
  save(){
    const rows=Object.entries(this.items),terminal=rows.filter(([,v])=>['accepted','failed','expired'].includes(v.status));
    for(const [id] of terminal.slice(0,Math.max(0,rows.length-200)))delete this.items[id];
    const tmp=this.file+'.tmp';fs.writeFileSync(tmp,JSON.stringify({version:1,items:this.items}),{mode:0o600});fs.renameSync(tmp,this.file);
  }
  enqueue(body){
    if(!/^[a-f0-9]{64}$/.test(body.relayId))throw Error('INVALID_RELAY_ID');
    if(this.items[body.relayId])return body.relayId;
    if(Object.values(this.items).filter(v=>['pending','waiting_download'].includes(v.status)).length>=100)throw Error('RELAY_QUEUE_FULL');
    this.items[body.relayId]={body,status:'pending',created:this.now(),attempts:0,expires:this.now()+(body.files?.length?600000:45000)};
    this.save();void this.attempt(body.relayId);return body.relayId;
  }
  resume(){for(const [id,v] of Object.entries(this.items))if(['pending','waiting_download'].includes(v.status))void this.attempt(id);}
  async attempt(id){
    const item=this.items[id];if(this.stopped||!item||this.active.has(id)||!['pending','waiting_download'].includes(item.status))return;
    if(this.now()>=item.expires){item.status='expired';item.error='RELAY_RETRY_EXPIRED';this.save();return;}
    this.active.add(id);item.attempts++;this.save();
    try{
      if(item.body.files?.length){
        const health=await this.fetch('http://127.0.0.1:11230/health',{headers:{authorization:'Bearer '+this.token},redirect:'error',signal:AbortSignal.timeout(5000)});
        const state=await health.json();
        if(!health.ok||state.ok!==true||state.fileInput!=='verified-local-v1')throw Error('FILE_BACKEND_NOT_LOADED');
      }
      const r=await this.fetch('http://127.0.0.1:11230/wake',{method:'POST',headers:{authorization:'Bearer '+this.token,'content-type':'application/json'},body:JSON.stringify(item.body),redirect:'error',signal:AbortSignal.timeout(20000)});
      const result=await r.json();
      if(r.ok&&result.ok===true){if(item.body.files?.length&&result.fileInput!=='verified-local-v1')throw Error('FILE_BACKEND_NOT_LOADED');item.status='accepted';item.sessionId=result.sessionId;delete item.error;}
      else if(r.status===409&&result.error==='file_pending'){item.status='waiting_download';item.error='FILE_NOT_DOWNLOADED';}
      else if(r.status===401||r.status===403||r.status===400){item.status='failed';item.error='RELAY_REJECTED';}
      else{item.status='pending';item.error='RELAY_BACKEND_NOT_READY';}
    }catch(error){item.status='pending';item.error=error.message==='FILE_BACKEND_NOT_LOADED'?'FILE_BACKEND_NOT_LOADED':'RELAY_TRANSPORT_UNCERTAIN';}
    finally{
      this.active.delete(id);
      if(['pending','waiting_download'].includes(item.status)){
        if(this.now()>=item.expires||item.attempts>=120){item.status='expired';item.error='RELAY_RETRY_EXPIRED';}
        else if(!this.stopped)this.timers.set(id,this.schedule(()=>{this.timers.delete(id);void this.attempt(id);},item.body.files?.length?5000:8000));
      }
      this.save();this.log('[Relay] '+item.status+' files='+(item.body.files?.length??0));
    }
  }
  stop(){this.stopped=true;for(const timer of this.timers.values())this.cancel(timer);this.timers.clear();}
}
