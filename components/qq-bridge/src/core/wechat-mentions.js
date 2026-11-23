/** Member references are generated locally; model text never supplies wxids. */
export function mentionChoices(members, rows, limit=20) {
  const recent=new Set(rows.map(row=>String(row.sender_id)));
  const valid=members.filter(m=>/^\d+$/.test(String(m.id))&&m.name&&m.name.length<=80);
  return [...valid.filter(m=>recent.has(String(m.id))),...valid.filter(m=>!recent.has(String(m.id)))].slice(0,limit);
}

export function mentionSegments(text, members=[]) {
  const segments=[],used=new Set();let offset=0,count=0;
  for(const match of String(text).matchAll(/\[AT:M([1-9]\d?)\]/g)) {
    const member=members[Number(match[1])-1];
    if(!member||used.has(String(member.id))||++count>3)throw new Error('INVALID_MENTION_REFERENCE');
    used.add(String(member.id));
    if(match.index>offset)segments.push({type:'text',data:{text:text.slice(offset,match.index)}});
    segments.push({type:'at',data:{qq:String(member.id),name:member.name}});
    offset=match.index+match[0].length;
  }
  if(offset<text.length)segments.push({type:'text',data:{text:text.slice(offset)}});
  if(segments.some(s=>s.type==='text'&&/\[AT:/i.test(s.data.text)))throw new Error('INVALID_MENTION_REFERENCE');
  return {segments,text:segments.map(s=>s.type==='at'?'@'+s.data.name+'\u2005':s.data.text).join(''),count};
}

export function validNativeMentions(source, targets) {
  if(typeof source!=='string'||source.length>65536||/<!DOCTYPE|<!ENTITY/i.test(source))return false;
  const match=/<atuserlist>\s*(?:<!\[CDATA\[([\s\S]*?)\]\]>|([^<]*))\s*<\/atuserlist>/i.exec(source);
  if(!match)return false;
  const actual=(match[1]??match[2]).split(',').map(s=>s.trim()).filter(Boolean);
  return actual.length===targets.length&&actual.every((value,i)=>value===targets[i]);
}
