import fs from 'node:fs';
import path from 'node:path';

/** Exact commands bypass the social LLM and are verified again by the reader. */
export class OwnerTaskTool {
  constructor({configFile,ioFile,fetchImpl=fetch,log=()=>{}}){
    Object.assign(this,{configFile,ioFile,fetchImpl,log});this.polling=false;
    this.intents=JSON.parse(fs.readFileSync(path.join(path.dirname(configFile),'owner-task-intents.json'),'utf8'));
  }
  config(){return JSON.parse(fs.readFileSync(this.configFile,'utf8').replace(/^\uFEFF/,''));}
  strip(text){
    const cfg=this.config();let value=String(text??'').trim();
    const aliases=[...cfg.account.nicknames,cfg.persona.default].sort((a,b)=>b.length-a.length);
    for(const alias of aliases){
      if(value.startsWith('@'+alias)&&(!value[alias.length+1]||/\s/u.test(value[alias.length+1]))){value=value.slice(alias.length+1).trimStart();break;}
    }
    for(const alias of aliases)if(value.startsWith(alias)&&/[，,:：\s]/u.test(value[alias.length]??'')){value=value.slice(alias.length+1).trimStart();break;}
    return value;
  }
  matches(message){
    if(this.config().wechat?.owner_tasks?.enabled!==true||message.forwardedRecord||message.images?.length)return false;
    const text=this.strip(message.text),match=pattern=>new RegExp(pattern,'i').test(text);
    if(match(this.intents.explicit))return true;
    if(String(message.sender_id)!==String(this.config().wechat.relationships?.owner?.id))return false;
    if(this.intents.status.some(match))return true;
    if(match(this.intents.chat))return false;
    return this.intents.work.some(match);
  }
  async api(action,body){
    const io=JSON.parse(fs.readFileSync(this.ioFile,'utf8').replace(/^\uFEFF/,''));
    const base=new URL(io.reader_base_url);
    if(base.protocol!=='http:'||base.hostname!=='127.0.0.1'||base.pathname!=='/'||base.search||base.hash||base.username||base.password)throw new Error('OWNER_TASK_READER_LOOPBACK_REQUIRED');
    const response=await this.fetchImpl(base.origin+'/api/v1/owner-tasks/'+action,{method:'POST',headers:{authorization:'Bearer '+io.reader_token,'content-type':'application/json'},body:JSON.stringify(body),redirect:'error',signal:AbortSignal.timeout(40000)});
    let result;
    try{result=JSON.parse(await response.text());}
    catch{throw Object.assign(new Error('OWNER_TASK_INVALID_RESPONSE'),{status:response.status});}
    if(!result||typeof result!=='object'||Array.isArray(result))throw Object.assign(new Error('OWNER_TASK_INVALID_RESPONSE'),{status:response.status});
    if(!response.ok)throw Object.assign(new Error(result.error??'OWNER_TASK_REQUEST_FAILED'),{status:response.status});
    return result;
  }
  async execute(message){
    const owner=this.config().wechat.relationships?.owner;
    // Fail before the RPC as well; the reader independently proves the sender.
    if(!owner||String(message.sender_id)!==String(owner.id))return `这个工具只接${owner?.name||'主人'}本人的任务，转述和冒认都不算。`;
    try{
      const result=await this.api('command',{conversationKey:`wechat:${message.kind}:${message.conversation_id}`,messageId:message.message_id});
      return result.text;
    }catch(error){
      this.log('[OwnerTask] command denied/failed: '+error.message);
      if(error.status===403)return '这条消息没有通过主人身份核验，我没有派任务。';
      return '这次没接上，我还没确认任务是否收到。';
    }
  }
  async poll(deliver,deliverFile){
    if(this.polling||this.config().wechat?.owner_tasks?.enabled!==true)return;
    this.polling=true;
    try{
      const result=await this.api('poll',{});
      for(const item of result.notifications??[]){
        let text=item.text;
        for(const file of item.files??[]){
          if(!['pending','sending'].includes(file.state)||!deliverFile)continue;
          const proof={jobId:item.id,fileId:file.id,conversationKey:item.source_key};
          await this.api('artifact-delivery',{...proof,state:'sending'});
          try{
            const receipt=await deliverFile(item.source_key,item.id,file.id);
            const status=await this.api('artifact-delivery',{...proof,state:receipt?'delivered':'pending',...(receipt?{receipt}:{})});
            if(status.text)text=status.text;
          }catch(error){
            const safe=['SENDER_BUSY','NATIVE_FILE_UNAVAILABLE','CONVERSATION_BUSY'].includes(error.code??error.message);
            await this.api('artifact-delivery',{...proof,state:safe?'pending':'unknown'});
            this.log('[OwnerTask] attachment delivery: '+error.message);
          }
        }
        if(item.textPending===false)continue;
        await this.api('delivery',{jobId:item.id,state:'sending'});
        try{
          const sent=await deliver(item.source_key,text.slice(0,1200));
          await this.api('delivery',{jobId:item.id,state:sent?'delivered':'pending'});
        }catch(error){
          // A crash or uncertain receipt must never produce an automatic resend.
          await this.api('delivery',{jobId:item.id,state:error.message==='SENDER_BUSY'?'pending':'unknown'});
          this.log('[OwnerTask] result delivery: '+error.message);
        }
      }
    }catch(error){this.log('[OwnerTask] poll: '+error.message);}
    finally{this.polling=false;}
  }
}
