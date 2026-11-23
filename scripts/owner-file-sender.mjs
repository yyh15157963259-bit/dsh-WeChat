import fs from 'node:fs';
import path from 'node:path';
import {setTimeout as sleep} from 'node:timers/promises';
const fail=code=>{throw Object.assign(new Error(code),{code});};
const keyOf=row=>`${row.localId}:${row.serverId}:${row.createTime}`;
export function matchesTaskFile(row,file,created){
  return row.isSend&&[49,6*4294967296+49].includes(row.localType)&&row.createTime>=created-1&&
    Number.isSafeInteger(Number(row.localId))&&Number(row.localId)>0&&/^\d+$/.test(String(row.serverId))&&BigInt(row.serverId)>0n&&
    row.fileName===file.name&&row.fileBytes===file.bytes&&row.fileMd5===file.md5&&row.fileUploaded===true;
}
export class OwnerFileSender{
  constructor(adapter){
    this.adapter=adapter;this.file=path.join(adapter.directory,'state/artifact-file-delivery.json');this.entries={};
    if(fs.existsSync(this.file)){
      const value=JSON.parse(fs.readFileSync(this.file,'utf8'));
      if(value.version!==1||!value.entries||typeof value.entries!=='object')fail('FILE_DELIVERY_LEDGER_INVALID');
      this.entries=value.entries;
    }
  }
  persist(){const temp=this.file+'.tmp';fs.writeFileSync(temp,JSON.stringify({version:1,entries:this.entries}),{mode:0o600});fs.renameSync(temp,this.file);}
  async send(kind,target,jobId,fileId){
    const a=this.adapter;
    if(!['private','group'].includes(kind)||!/^[a-f0-9]{32}$/.test(jobId)||!/^[a-f0-9]{64}$/.test(fileId)||!a.allowed(kind,target))fail('CONVERSATION_NOT_ALLOWED');
    if(a.project.wechat.delivery?.ownerPrivateOnly&&(kind!=='private'||String(target)!==String(a.project.wechat.relationships.owner.id)))fail('OWNER_PRIVATE_DELIVERY_REQUIRED');
    const targetKey=`${kind}:${target}`;
    if(a.targetsSending.has(targetKey))fail('SENDER_BUSY');
    a.targetsSending.add(targetKey);
    try{
      const identity=await a.checkNative();const wxid=await a.resolveTarget(kind,target);const conversationKey=`wechat:${kind}:${target}`;
      const value=await a.json(a.api.reader_base_url,'/api/v1/owner-tasks/artifact',{method:'POST',headers:{Authorization:'Bearer '+a.api.reader_token,'Content-Type':'application/json'},body:JSON.stringify({jobId,fileId,conversationKey})},15000);
      const file=value.artifact;
      if(value.conversationKey!==conversationKey||file?.id!==fileId||!/^[a-f0-9]{64}$/.test(file.sha256??'')||!/^[a-f0-9]{32}$/.test(file.md5??'')||!Number.isSafeInteger(file.bytes)||file.bytes<=0||file.bytes>20*1024*1024)fail('ARTIFACT_BINDING_FAILED');
      const deliveryKey=[kind,target,jobId,fileId].join(':');let entry=this.entries[deliveryKey];
      const receipt=row=>({message_id:Number(row.localId),serverId:String(row.serverId),receipt:'wechat-server-id',media_type:'task-file',fileMd5:file.md5,fileBytes:file.bytes});
      const waitStable=async(find)=>{
        const deadline=Date.now()+(a.receiptOverride??55000);let last='',since=0;
        do{
          const row=find(await a.messages(wxid));
          if(row){const key=keyOf(row);if(last!==key){last=key;since=Date.now();}if(Date.now()-since>=(a.fileReceiptStableMs??1200))return row;}
          else{last='';since=0;}
          await sleep(a.pollMs);
        }while(Date.now()<deadline&&!a.stopped);
        fail('FILE_DELIVERY_UNCONFIRMED');
      };
      const existing=(await a.messages(wxid)).find(row=>matchesTaskFile(row,file,value.created));
      if(existing){
        const stable=await waitStable(rows=>rows.find(row=>Number(row.localId)===Number(existing.localId)&&matchesTaskFile(row,file,value.created)));
        const result=receipt(stable);this.entries[deliveryKey]={state:'delivered',sha256:file.sha256,receipt:result};this.persist();return result;
      }
      if(entry?.state==='delivered')return entry.receipt;
      if(!entry){
        if(!a.status.native_file_send)fail('NATIVE_FILE_UNAVAILABLE');
        entry=this.entries[deliveryKey]={state:'sending',sha256:file.sha256,started:Math.floor(Date.now()/1000),baseline:(await a.messages(wxid)).map(keyOf)};
        this.persist(); // Persist intent before the one and only native request.
        const accepted=await a.native('/SendFileMsg',{wxidorgid:wxid,path:file.path,sha256:file.sha256},identity.account);
        if(accepted.ret!==0)fail('FILE_NATIVE_REJECTED');
      }
      if(entry.sha256!==file.sha256)fail('FILE_DELIVERY_CONTENT_CHANGED');
      const row=await waitStable(rows=>rows.find(r=>!entry.baseline.includes(keyOf(r))&&matchesTaskFile(r,file,Math.max(value.created,entry.started))));
      const result=receipt(row);this.entries[deliveryKey]={state:'delivered',sha256:file.sha256,receipt:result};this.persist();a.status.confirmed_sends++;a.status.last_error='';return result;
    }finally{a.targetsSending.delete(targetKey);}
  }
}
