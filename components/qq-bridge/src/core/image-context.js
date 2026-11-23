/** Reattach one recent photo for an explicit follow-up after native offload. */
export function contextPhoto(rows, history, now=Date.now()/1000) {
  if(rows.some(row=>row.images?.length))return [];
  const last=rows.at(-1);
  const text=rows.map(row=>row.text??'').join('\n');
  if(!last||!/(?:图片|这张|那张|这道|题目|做一下|算一下|做错|算错|重新算|重新做|重做|看不清|(?:不是|是).{0,40}(?:次方|的.{0,3}方|指数|那一项))/.test(text))return [];
  const photo=history.findLast(row=>!row.outgoing&&!row.forwardedRecord&&row.timestamp<=last.timestamp&&last.timestamp-row.timestamp<=180&&now-row.timestamp<=240&&row.images?.some(image=>image.kind!=='sticker'));
  if(!photo)return [];
  return photo.images.filter(image=>image.kind!=='sticker').slice(0,1).map(image=>({...image,contextSource:{senderId:photo.sender_id,timestamp:photo.timestamp}}));
}
