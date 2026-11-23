import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

const digest=x=>crypto.createHash('sha256').update(x).digest('hex');
const ID=/^[a-f0-9]{64}$/;
export class FileRelayInput {
  constructor(root,{fetchImpl=fetch,resolveImages=null}={}){this.root=root;this.fetch=fetchImpl;this.resolveImages=resolveImages;this.inflight=new Map();this.accepted=new Map();}
  async resolve(key,files){
    if(!Array.isArray(files)||files.length>4||files.some(f=>!ID.test(f?.id??'')|| ![undefined,'image'].includes(f.kind)))throw Error('INVALID_FILE_REFERENCES');
    if(!files.length)return {ready:true,blocks:[]};
    if(!/^wechat:(private|group):\d+$/.test(key))throw Error('FILE_CONVERSATION_REQUIRED');
    const io=JSON.parse(fs.readFileSync(path.join(this.root,'state/wechat-io-config.json'),'utf8').replace(/^\uFEFF/,''));
    const base=new URL(io.reader_base_url);
    if(base.protocol!=='http:'||base.hostname!=='127.0.0.1'||base.username||base.password||base.pathname!=='/'||base.search||base.hash)throw Error('FILE_READER_LOOPBACK_REQUIRED');
    const blocks=[],waiting=[];
    const images=files.filter(f=>f.kind==='image');
    if(images.length){
      if(!this.resolveImages)throw Error('IMAGE_RELAY_NOT_AVAILABLE');
      blocks.push(...await this.resolveImages(key,images));
    }
    for(const {id} of [...new Map(files.filter(f=>f.kind!=='image').map(f=>[f.id,f])).values()]){
      const r=await this.fetch(base.origin+'/api/v1/files/'+id+'?conversationKey='+encodeURIComponent(key),{headers:{Authorization:'Bearer '+io.reader_token},redirect:'error',signal:AbortSignal.timeout(15000)});
      if(!r.ok)throw Error('FILE_READER_NOT_READY');
      const f=await r.json();
      if(f.fileId!==id||f.conversationKey!==key)throw Error('FILE_CONVERSATION_MISMATCH');
      if(f.status==='waiting_download'){waiting.push(id);continue;}
      if(f.status!=='ready'||typeof f.path!=='string'||!ID.test(f.sha256)||!/^[a-f0-9]{32}$/.test(f.md5)||!Number.isSafeInteger(f.bytes)||f.bytes<0||f.bytes>100*1024*1024||typeof f.name!=='string'||f.name.length>240)throw Error('INVALID_FILE_DATA');
      const folder=path.resolve(this.root,'state/files/incoming',id),file=path.resolve(f.path);
      if(path.dirname(file)!==folder)throw Error('FILE_STAGE_PATH_REJECTED');
      for(let node=file;;node=path.dirname(node)){
        if(fs.lstatSync(node).isSymbolicLink())throw Error('FILE_STAGE_LINK_REJECTED');
        if(node===path.resolve(this.root))break;
        if(path.dirname(node)===node)throw Error('FILE_STAGE_PATH_REJECTED');
      }
      if(!fs.statSync(file).isFile()||fs.statSync(file).size!==f.bytes)throw Error('FILE_INTEGRITY_FAILED');
      const sha=crypto.createHash('sha256'),md5=crypto.createHash('md5');let size=0;
      for await(const chunk of fs.createReadStream(file)){
        size+=chunk.length;if(size>f.bytes)throw Error('FILE_INTEGRITY_FAILED');sha.update(chunk);md5.update(chunk);
      }
      if(size!==f.bytes||sha.digest('hex')!==f.sha256||md5.digest('hex')!==f.md5)throw Error('FILE_INTEGRITY_FAILED');
      blocks.push({type:'text',text:'【微信收到的文件｜元数据与本机绝对路径】\n'+JSON.stringify({name:f.name,path:file,bytes:f.bytes,sha256:f.sha256})});
    }
    return waiting.length?{ready:false,files:waiting}:{ready:true,blocks};
  }
  deliver(agent,body,createMessage){
    const files=body.files??[],relayId=body.relayId;
    if(relayId!==undefined&&!ID.test(relayId))throw Error('INVALID_RELAY_ID');
    const text=String(body.message??'').slice(0,18000);
    const fingerprint=digest(JSON.stringify([body.conversationKey??'',text,body.context??[],files]));
    const key=String(agent.session.id)+'/'+(relayId??crypto.randomUUID());
    if(this.accepted.has(key)){if(this.accepted.get(key)!==fingerprint)throw Error('RELAY_ID_CONFLICT');return Promise.resolve({ready:true,deduplicated:true});}
    if(this.inflight.has(key))return this.inflight.get(key);
    const run=(async()=>{
      if(relayId){
        const old=agent.session.snapshotEvents().find(e=>e.type==='user/message'&&e.data?.source?.wechatRelayId===relayId);
        if(old){if(old.data.source.wechatRelayDigest!==fingerprint)throw Error('RELAY_ID_CONFLICT');return {ready:true,deduplicated:true};}
      }
      const result=await this.resolve(String(body.conversationKey??''),files);
      if(!result.ready)return result;
      const context=Array.isArray(body.context)?body.context.slice(-6).map(String).join('\n'):'';
      const content=[{type:'text',text:(context?`【微信上文】\n${context}\n\n`:'')+`【微信来话｜回话：保持当前人格，短句，不念参数、不报链路；发回微信时使用本机已配置的 wechat-send 工具】${text}`},...result.blocks];
      agent.followup(createMessage(content,{kind:'wechat-relay',...(relayId?{wechatRelayId:relayId,wechatRelayDigest:fingerprint}:{}),...(files.length?{wechatFileIds:files.filter(f=>f.kind!=='image').map(f=>f.id),socialImageIds:files.filter(f=>f.kind==='image').map(f=>f.id),conversationKey:body.conversationKey}:{})}));
      this.accepted.set(key,fingerprint);while(this.accepted.size>2000)this.accepted.delete(this.accepted.keys().next().value);
      return {ready:true};
    })();
    this.inflight.set(key,run);return run.finally(()=>this.inflight.delete(key));
  }
}
