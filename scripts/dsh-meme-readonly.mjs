import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {DatabaseSync} from 'node:sqlite';
const sha=b=>crypto.createHash('sha256').update(b).digest('hex');
const still=new Set(['.png','.jpg','.jpeg','.webp','.bmp']);
function animatedContainer(bytes,extension){
 if(extension==='.webp')for(let at=12;at+8<=bytes.length;){const type=bytes.toString('ascii',at,at+4),size=bytes.readUInt32LE(at+4);if(type==='ANIM'||type==='ANMF')return true;at+=8+size+(size%2);}
 if(extension==='.png')for(let at=8;at+12<=bytes.length;){const size=bytes.readUInt32BE(at),type=bytes.toString('ascii',at+4,at+8);if(type==='acTL')return true;at+=12+size;}
 return false;
}
// Read existing enabled packs only. No sync, import, caption, collection or image writes.
export function readMemeImages(settingsFile){
 const settings=JSON.parse(fs.readFileSync(settingsFile,'utf8').replace(/^\uFEFF/,''));
 const root=path.resolve(settings.packsDir||path.join(path.dirname(settingsFile),'meme-packs'));
 const result=[],seen=new Set(),missingPacks=[];let indexed=0,animated=0;
 for(const id of settings.enabledPacks??[]){
  if(typeof id!=='string'||!/^[-\w]+$/.test(id))continue;
  const pack=path.join(root,id),file=path.join(pack,'index.db');
  if(!fs.existsSync(file)){missingPacks.push(id);continue;}
  if(fs.lstatSync(pack).isSymbolicLink()||fs.lstatSync(file).isSymbolicLink())throw Error('MEME_COLLECTION_LINK_REJECTED');
  const db=new DatabaseSync(file,{readOnly:true});let rows;
  try{db.exec('PRAGMA query_only=ON');rows=db.prepare('SELECT path,caption,keywords FROM memes').all();}finally{db.close();}
  indexed+=rows.length;
  for(const row of rows){
   if(typeof row.path!=='string'||path.isAbsolute(row.path))continue;
   const source=path.resolve(pack,row.path),relative=path.relative(pack,source);
   if(relative.startsWith('..')||path.isAbsolute(relative)||!fs.existsSync(source))continue;
   let linked=false;for(let p=source;p!==root;p=path.dirname(p)){if(fs.lstatSync(p).isSymbolicLink()){linked=true;break;}if(path.dirname(p)===p){linked=true;break;}}
   if(linked)continue;
   const s=fs.statSync(source);if(!s.isFile()||s.nlink>1||s.size<1||s.size>20*1024*1024)continue;
   if(path.extname(source).toLowerCase()==='.gif'){animated++;continue;} // Animation stays on verified type47.
   if(!still.has(path.extname(source).toLowerCase()))continue;
   const bytes=fs.readFileSync(source);if(animatedContainer(bytes,path.extname(source).toLowerCase())){animated++;continue;}
   const digest=sha(bytes);if(seen.has(digest))continue;seen.add(digest);
   result.push({id:'P'+BigInt('0x'+digest.slice(0,12)).toString(),path:source,sha256:digest,description:String(row.caption||path.basename(source)).slice(0,120),keywords:String(row.keywords||'').slice(0,250),source:'dsh-meme',pack:id});
  }
 }
 if(new Set(result.map(i=>i.id)).size!==result.length)throw Error('MEME_IMAGE_ID_COLLISION');
 return {images:result,stats:{indexed,staticImages:result.length,animatedKeptOnStickerChannel:animated,missingPacks,readOnly:true}};
}
export function chooseMemeImages(images,query='',limit=6){
 const q=String(query).toLowerCase(),terms=[...new Set(q.match(/[a-z0-9]{2,}|[\u4e00-\u9fff]{2}/g)||[])];
 const score=item=>{const s=(item.description+' '+(item.keywords||'')).toLowerCase();return terms.reduce((n,t)=>n+(s.includes(t)?t.length:0),0);};
 return [...images].sort((a,b)=>score(b)-score(a)||sha(Buffer.from(q+a.id)).localeCompare(sha(Buffer.from(q+b.id)))).slice(0,limit);
}
