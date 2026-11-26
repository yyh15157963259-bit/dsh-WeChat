import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { FriendAutoAccept, nativeRequestIdFor } from '../scripts/friend-auto-accept.mjs';
const account='wxid_fixture_account',id='a'.repeat(64);
function fixture(t, options={}) {
  const root=fs.mkdtempSync(path.join(os.tmpdir(),'wechat-friend-test-'));
  t.after(()=>fs.rmSync(root,{recursive:true,force:true}));
  fs.mkdirSync(path.join(root,'config'));
  const config=path.join(root,'config/wechatagent.json');
  fs.writeFileSync(config,JSON.stringify({wechat:{friend_requests:{auto_accept:true,account,enabled_since:100}}}));
  const candidate={requestId:id,account,username:'wxid_fixture_incoming',verifyUsername:'v3_'+('a'.repeat(198))+'@stranger',ticket:'v4_ticket_sample_only',scene:14,timestamp:101};
  const nativeResponse={requestId:nativeRequestIdFor(id),account,binding:{operation:'accept_incoming_friend'},serverAccepted:true,
    proof:{nativeCalls:1,transportType:0,transportCode:0,serverRet:0,stockSuccess:true,opcode:3,responseSha256:'b'.repeat(64)}};
  let sends=0,received=false,reads=0;
  const worker=new FriendAutoAccept({root,account,
    reader:async route=>{
      if(route.includes('/'+id))return {success:true,requestId:id,account,currentFriend:received,contactState:received?[1,3,0]:null};
      reads++;return {success:true,account,requests: options.disappear && reads>1?[]:received?[]:[candidate]};
    },
    native:async(route,body)=>{
      if(route.endsWith('capabilities'))return {ready:true,operation:'accept_incoming_only'};
      if(route.endsWith('/accept')){assert.match(body.requestId,/^[a-f0-9]{32}$/);assert.equal(body.requestId,nativeRequestIdFor(candidate.requestId));assert.equal(body.username,candidate.verifyUsername);assert.notEqual(body.username,candidate.username);sends++;received=true;if(options.timeout)throw Error('network timeout after accepted');return nativeResponse;}
      if(route.endsWith('/result')){assert.equal(body.requestId,nativeRequestIdFor(candidate.requestId));return nativeResponse;}
      throw Error('Unexpected native route');
    },
  });
  return {worker,root,config,candidate,nativeResponse,sends:()=>sends,received:()=>received};
}
test('one real candidate is confirmed using direct server and independent contact proofs',async t=>{
  const f=fixture(t);await f.worker.tick();await f.worker.tick();
  assert.equal(f.sends(),1);assert.equal(f.worker.status.confirmed,1);
  const j=JSON.parse(fs.readFileSync(path.join(f.root,'state/friend-requests',id+'.json')));
  assert.equal(j.confirmed,true);assert.equal(JSON.stringify(j).includes('v4_ticket_sample_only'),false);
  assert.equal(j.requestId.length,64);assert.equal(j.nativeRequestId.length,32);
});
test('64-character inbox identity maps deterministically to a separate native 32-character ID',()=>{
  assert.match(nativeRequestIdFor(id),/^[a-f0-9]{32}$/);
  assert.equal(nativeRequestIdFor(id),nativeRequestIdFor(id));
  assert.notEqual(nativeRequestIdFor(id),nativeRequestIdFor('b'.repeat(64)));
  assert.throws(()=>nativeRequestIdFor('a'.repeat(32)));
});
test('unknown response is recovered read-only and never approved twice, including restart',async t=>{
  const f=fixture(t,{timeout:true});await f.worker.tick();
  const restarted=new FriendAutoAccept({root:f.root,account,reader:f.worker.reader,native:f.worker.native});await restarted.tick();
  assert.equal(f.sends(),1);assert.equal(restarted.status.confirmed,1);
});
test('candidate removed during fresh inbox check is not submitted',async t=>{
  const f=fixture(t,{disappear:true});await f.worker.tick();assert.equal(f.sends(),0);
});
test('wrong account disables processing',async t=>{
  const f=fixture(t);f.candidate.account='different';await f.worker.tick();assert.equal(f.sends(),0);assert.equal(f.worker.status.ready,false);
});
test('stop switch prevents any native calls',async t=>{
  const f=fixture(t);fs.writeFileSync(f.config,JSON.stringify({wechat:{friend_requests:{auto_accept:false}}}));
  await f.worker.tick();assert.equal(f.sends(),0);assert.equal(f.worker.status.enabled,false);
});
test('server response without contact proof remains unconfirmed',async t=>{
  const f=fixture(t);f.worker.reader=async route=>route.includes('/'+id)?{success:true,requestId:id,account,currentFriend:false,contactState:[0,0,0]}:{success:true,account,requests:[f.candidate]};
  await f.worker.tick();await f.worker.tick();assert.equal(f.sends(),1);assert.equal(f.worker.status.confirmed,0);assert.equal(f.worker.status.uncertain,1);
});
test('native rejection or wrong request cannot become confirmed',async t=>{
  const f=fixture(t);f.nativeResponse.proof.serverRet=-24;await f.worker.tick();await f.worker.tick();assert.equal(f.sends(),1);assert.equal(f.worker.status.confirmed,0);
});
test('native group identifier is rejected before reservation',async t=>{
  const f=fixture(t);f.candidate.verifyUsername='v3_'+('a'.repeat(198))+'@chatroom';
  await f.worker.tick();assert.equal(f.sends(),0);assert.equal(f.worker.status.ready,false);
});
test('explicit server rejection is distinguished and is never automatically retried',async t=>{
  const f=fixture(t);Object.assign(f.nativeResponse.proof,{source:'direct_original_verifyuser_response',serverRet:-24,stockCode:-24,transportCode:-24,stockSuccess:false});f.nativeResponse.serverAccepted=false;
  await f.worker.tick();await f.worker.tick();assert.equal(f.sends(),1);assert.equal(f.worker.status.confirmed,0);assert.equal(f.worker.status.rejected,1);assert.equal(f.worker.status.uncertain,0);
});
