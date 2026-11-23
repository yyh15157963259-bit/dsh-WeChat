/** Numeric OneBot IDs are aliases, never native WeChat usernames. */
export async function resolveTextTarget(target, resolve) {
  const value=String(target??'').trim();
  if(!value||/[\r\n\0]/.test(value))throw Error('INVALID_WECHAT_TARGET');
  if(!/^\d+$/.test(value))return value;
  const wxid=await resolve('private',value);
  if(typeof wxid!=='string'||!wxid.trim()||/^\d+$/.test(wxid)||/[\r\n\0]/.test(wxid))throw Error('WECHAT_TARGET_NOT_RESOLVED');
  return wxid;
}
