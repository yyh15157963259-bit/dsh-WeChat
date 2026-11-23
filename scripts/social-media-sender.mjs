import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {spawn} from 'node:child_process';
import {setTimeout as sleep} from 'node:timers/promises';
import {matchesTaskFile} from './owner-file-sender.mjs';
import {readMemeImages,chooseMemeImages} from './dsh-meme-readonly.mjs';
const fail=code=>{throw Object.assign(new Error(code),{code});};
const identity=row=>`${row.localId}:${row.serverId}:${row.createTime}`;
const hash=(data,algorithm='sha256')=>crypto.createHash(algorithm).update(data).digest('hex');
export class SocialMediaSender {
  constructor(adapter){this.adapter=adapter;this.file=path.join(adapter.directory,'state/social-media-deliveries.json');this.state=fs.existsSync(this.file)?JSON.parse(fs.readFileSync(this.file,'utf8')):{version:1,entries:{}};if(this.state.version!==1||!this.state.entries)fail('SOCIAL_MEDIA_LEDGER_INVALID');}
  config(){
    const file=path.join(this.adapter.directory,'state/social-behavior.json');
    if(!fs.existsSync(file))fail('SOCIAL_MEDIA_CONFIG_MISSING');
    try{return JSON.parse(fs.readFileSync(file,'utf8').replace(/^\uFEFF/,''));}
    catch{fail('SOCIAL_MEDIA_CONFIG_INVALID');}
  }
  save(){const temp=this.file+'.tmp';fs.writeFileSync(temp,JSON.stringify(this.state));fs.renameSync(temp,this.file);}
  allowed(target){const a=this.adapter;a.reload();return a.allowed('private',target)&&!(a.project.wechat.delivery?.ownerPrivateOnly&&String(target)!==String(a.project.wechat.relationships.owner.id));}
  imageCatalog(c){
    const configured=c.media?.images??[];
    if(!['dsh-meme','dsh-meme-native47'].includes(c.media?.gallery?.kind))return {images:configured,stats:null};
    const catalog=readMemeImages(c.media.gallery.settingsFile);
    let images=[...configured,...catalog.images.filter(i=>!configured.some(c=>c.id===i.id))];
    if(c.media?.imageTransport==='emoji-47'){
      const file=path.join(this.adapter.directory,'state/stickers/bigfish-public.json');
      const prepared=fs.existsSync(file)?JSON.parse(fs.readFileSync(file,'utf8')).stickers??[]:[];
      images=images.map(image=>{const sticker=prepared.find(s=>s.public===true&&!s.legacyAlias&&s.sourceSha256===image.sha256&&/^[a-f0-9]{64}$/.test(s.id)&&fs.existsSync(s.path));return {...image,...(sticker?{stickerId:sticker.id}:{})};});
      catalog.stats.native47Images=images.filter(i=>i.stickerId).length;
      catalog.stats.unpreparedForNative47=images.filter(i=>!i.stickerId).length;
    }
    return {images,stats:catalog.stats};
  }
  async choices(target,query=''){
    if(!this.allowed(target))fail('CONVERSATION_NOT_ALLOWED');
    const c=this.config();let voice=false;
    if(c.media?.voice===true){try{const socket=await import('node:net');voice=await new Promise(resolve=>{const s=socket.createConnection({host:'127.0.0.1',port:9880});const done=v=>{s.destroy();resolve(v);};s.setTimeout(500);s.once('connect',()=>done(true));s.once('error',()=>done(false));s.once('timeout',()=>done(false));});}catch{}}
    const catalog=this.imageCatalog(c);
    return {voice,images:chooseMemeImages(catalog.images.filter(item=>fs.existsSync(item.path)&&(c.media?.imageTransport!=='emoji-47'||item.stickerId)),query).map(({id,description})=>({id,description,...(c.media?.imageTransport==='emoji-47'?{transport:'emoji-47'}:{})})),gallery:catalog.stats,imageTransport:c.media?.imageTransport??'native-image'};
  }
  async prepareVoice(text){
    const a=this.adapter;
    return new Promise((resolve,reject)=>{
      const python=this.config().media?.voicePython??a.project.runtime.python;
      const child=spawn(python,['-X','utf8',path.join(a.directory,'scripts/social-voice-prepare.py')],{windowsHide:true,stdio:['pipe','pipe','pipe']});
      let output='',error='';const timer=setTimeout(()=>{child.kill();reject(Object.assign(Error('VOICE_PREPARATION_TIMEOUT'),{code:'VOICE_PREPARATION_TIMEOUT'}));},115000);
      child.stdin.end(text);child.stdout.on('data',c=>output+=c);child.stderr.on('data',c=>error+=c);
      child.once('error',e=>{clearTimeout(timer);reject(e);});child.once('close',code=>{clearTimeout(timer);if(code!==0)return reject(Object.assign(Error('VOICE_PREPARATION_FAILED'),{code:'VOICE_PREPARATION_FAILED'}));try{resolve(JSON.parse(output.trim()));}catch(e){reject(e);}});
    });
  }
  async send(target,media,requestId){
    const a=this.adapter;
    if(!this.allowed(target)||!/^[a-f0-9]{64}$/.test(requestId)||!['voice','image','inspect'].includes(media?.kind))fail('SOCIAL_MEDIA_REQUEST_INVALID');
    const targetKey='private:'+target;if(a.targetsSending.has(targetKey))fail('SENDER_BUSY');
    // The main-session CLI and the OneBot service share the same native sender.
    // Their in-memory locks are insufficient across these separate processes.
    const lockPath=path.join(a.directory,'state','social-media-lock-'+target+'.lock');let lock;
    try{lock=fs.openSync(lockPath,'wx');}
    catch(error){
      if(error.code!=='EEXIST')throw error;
      const prior=JSON.parse(fs.readFileSync(lockPath,'utf8'));let alive=false;
      try{process.kill(prior.pid,0);alive=true;}catch{}
      if(alive)fail('SENDER_BUSY');
      fs.unlinkSync(lockPath);lock=fs.openSync(lockPath,'wx');
    }
    fs.writeFileSync(lock,JSON.stringify({pid:process.pid,started:Date.now()}));
    a.targetsSending.add(targetKey);
    try{
      if(fs.existsSync(this.file)){
        this.state=JSON.parse(fs.readFileSync(this.file,'utf8'));
        if(this.state.version!==1||!this.state.entries)fail('SOCIAL_MEDIA_LEDGER_INVALID');
      }
      const c=this.config(),key=target+':'+requestId;let entry=this.state.entries[key];
      if(media.kind==='inspect'&&!entry)fail('SOCIAL_MEDIA_RECORD_NOT_FOUND');
      const signature=media.kind==='inspect'?entry.signature:hash(JSON.stringify(media.kind==='image'&&c.media?.imageTransport==='emoji-47'?{...media,transport:'emoji-47'}:media));
      if(entry&&entry.signature!==signature)fail('SOCIAL_MEDIA_CONTENT_CHANGED');
      if(!entry){
        const duplicate=Object.entries(this.state.entries).find(([k,e])=>k.startsWith(target+':')&&e.signature===signature&&e.state!=='rejected'&&
          (e.state!=='delivered'||Date.now()/1000-e.started<180));
        if(duplicate){entry=this.state.entries[key]=duplicate[1];this.save();}
      }
      if(entry?.state==='delivered')return entry.receipt;
      const account=await a.checkNative(),wxid=await a.resolveTarget('private',target);
      if(!entry){
        let artifact;const native47=media.kind==='image'&&c.media?.imageTransport==='emoji-47';
        if(media.kind==='voice'){
          if(!c.media?.voice||typeof media.text!=='string'||!media.text.trim()||media.text.length>120)fail('VOICE_NOT_ALLOWED');
          artifact=await this.prepareVoice(media.text);
        }else{
          const item=this.imageCatalog(c).images.find(item=>item.id===media.id);if(!item)fail('IMAGE_NOT_OFFERED');
          const bytes=fs.readFileSync(item.path);if(bytes.length>20*1024*1024||hash(bytes)!==item.sha256)fail('IMAGE_CATALOG_CONTENT_CHANGED');
          const source=fs.realpathSync(item.path);
          artifact={path:source,sha256:item.sha256,name:path.basename(source),bytes:bytes.length,md5:hash(bytes,'md5')};
          if(native47){
            if(!item.stickerId)fail('IMAGE_TYPE47_NOT_PREPARED');
            if(a.status.native_emoji_send!==true)fail('IMAGE_TYPE47_COMPONENT_REQUIRED');
            const sticker=a.preparedSticker(item.stickerId,'wechat:private:'+target);
            artifact={path:sticker.path,sha256:sticker.id,name:path.basename(sticker.path),bytes:sticker.fields.len,md5:sticker.fields.md5,sourcePath:source,sourceSha256:item.sha256,stickerId:sticker.id};
          }else{
          let checked;
          try{checked=await a.native('/WeChatAgent/CheckImagePath',{path:source,sha256:item.sha256},account.account);}
          catch(error){if(error.httpStatus===404||error.code==='API_HTTP_404')fail('IMAGE_NATIVE_UPDATE_REQUIRED');throw error;}
          if(checked.revision!=='gallery-original-sha256-v1'||checked.sent!==false)fail('IMAGE_PATH_CHECK_UNVERIFIED');
          if(checked.allowed!==true)fail('IMAGE_SOURCE_REJECTED_BEFORE_SEND');
          }
        }
        if(!this.allowed(target))fail('CONVERSATION_NOT_ALLOWED');
        entry=this.state.entries[key]={state:'submitting',signature,kind:media.kind,transport:native47?'emoji-47':media.kind==='image'?'native-image':'voice',media,artifact,started:Math.floor(Date.now()/1000),baseline:(await a.messages(wxid)).map(identity)};
        this.save(); // The ledger survives a process exit during the native call.
        if(native47){
          const receipt=await a.sendSticker('private',target,artifact.stickerId,this);
          if(receipt.receipt!=='wechat-server-id'||receipt.actual_message_type!==47||receipt.assetMd5!==artifact.md5)fail('IMAGE_TYPE47_RECEIPT_REQUIRED');
          entry.state='delivered';entry.receipt=receipt;this.save();return receipt;
        }
        let accepted;
        try{
          accepted=media.kind==='voice'?await a.native('/VoiceSubmit',{recipient:wxid,silkHex:fs.readFileSync(artifact.path).toString('hex'),quantity:artifact.duration_ms},account.account):await a.native('/SendImageMsg',{wxidorgid:wxid,path:artifact.path,sha256:artifact.sha256},account.account);
        }catch(error){
          // Only explicit pre-send rejections are final. A timeout or native
          // execution failure stays uncertain and must never trigger a retry.
          if(entry.kind==='image'&&['Invalid image path','Version or account mismatch','Busy'].includes(error.nativeError)&&[400,409,429].includes(error.httpStatus)){
            entry.state='rejected';entry.rejection={httpStatus:error.httpStatus,reason:error.nativeError,beforeSend:true};this.save();
          }
          throw error;
        }
        if(accepted.ret!==0){entry.state='rejected';this.save();fail('SOCIAL_MEDIA_NATIVE_REJECTED');}
        entry.state='accepted_unconfirmed';entry.acceptedAt=Math.floor(Date.now()/1000);this.save();
      }
      if(entry.state==='rejected')fail('SOCIAL_MEDIA_NATIVE_REJECTED');
      const deadline=Date.now()+(a.receiptOverride??55000);let stable='',since=0;
      do{
        const candidates=(await a.messages(wxid)).filter(row=>{
          if(entry.baseline.includes(identity(row))||!row.isSend||!/^\d+$/.test(String(row.serverId))||BigInt(row.serverId)<=0n||row.createTime<entry.started-1)return false;
          if(entry.kind==='image'&&entry.transport==='emoji-47'){
            if(row.localType!==47||(row.stickerMd5??/\bmd5=["']([a-f0-9]{32})/i.exec(row.fullText??'')?.[1])!==entry.artifact.md5)return false;
          }else if(entry.kind==='image'&&entry.transport!=='native-image')return matchesTaskFile(row,entry.artifact,entry.started);
          else if(entry.kind==='image'&&row.localType!==3)return false;
          const reported=row.voiceLength??row.voiceDuration??/voicelength\s*=\s*["'](\d+)/i.exec(row.fullText??row.content??row.rawContent??'')?.[1];
          if(entry.kind==='voice'&&(row.localType!==34||reported!==undefined&&Number(reported)!==entry.artifact.duration_ms))return false;
          const nextStart=Math.min(Infinity,...Object.entries(this.state.entries).filter(([k,e])=>k.startsWith(target+':')&&e!==entry&&e.started>entry.started).map(([,e])=>e.started));
          // NT sometimes exposes only a type-34 placeholder. In that case a
          // unique new sender/server receipt must lie in this submission's
          // bounded window, before the next recorded submission to this peer.
          return row.createTime<nextStart&&row.createTime<=(entry.acceptedAt??entry.started)+10;
        });
        const row=candidates.length===1?candidates[0]:null;
        if(row){const id=identity(row);if(stable!==id){stable=id;since=Date.now();}if(Date.now()-since>=(a.fileReceiptStableMs??1200)){
          const receipt={receipt:'wechat-server-id',serverId:String(row.serverId),message_id:Number(row.localId),media_type:entry.kind==='voice'?'wechat-voice':entry.transport==='emoji-47'?'wechat-sticker':entry.transport==='native-image'?'wechat-image':'original-image-file',...(entry.transport==='emoji-47'?{actual_message_type:47,transport:'emoji-47',assetMd5:entry.artifact.md5,assetBytes:entry.artifact.bytes}:{})};
          entry.state='delivered';entry.receipt=receipt;this.save();return receipt;
        }}else{stable='';since=0;}
        await sleep(a.pollMs);
      }while(Date.now()<deadline&&!a.stopped);
      fail('SOCIAL_MEDIA_DELIVERY_UNCONFIRMED');
    }finally{a.targetsSending.delete(targetKey);if(lock!==undefined){fs.closeSync(lock);fs.unlinkSync(lockPath);}}
  }
}
