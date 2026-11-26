import {createHash} from 'node:crypto';
export const SYSTEM_WECHAT_USERNAMES = Object.freeze([
  'weixin','weixinreminder','notifymessage','notification_messages',
  'filehelper','fmessage','medianote','newsapp','floatbottle',
  'qmessage','tmessage','qqmail','feedsapp','voiceinputapp',
  'blogapp','facebookapp','brandsessionholder',
]);
const reserved=new Set(SYSTEM_WECHAT_USERNAMES);
const idFor=username=>String(createHash('sha256').update(username).digest().readBigUInt64BE(0)%2147483647n+1n);
const reservedIds=new Set(SYSTEM_WECHAT_USERNAMES.map(idFor));
export function isSocialWechatSession(username){
  if(typeof username!=='string'||!username||username.length>256)return false;
  const value=username.toLowerCase();
  if(reserved.has(value)||value.startsWith('gh_'))return false;
  if(value.endsWith('@chatroom'))return value.length>9;
  return !value.includes('@');
}
export function isBlockedWechatTarget(kind,id){return kind==='private'&&reservedIds.has(String(id));}
export function isSocialWechatConversationKey(key){
  const match=/^wechat:(private|group):([1-9]\d*)$/.exec(String(key));
  return !!match&&!isBlockedWechatTarget(match[1],match[2]);
}
