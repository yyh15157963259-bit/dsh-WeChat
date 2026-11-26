import test from 'node:test';
import assert from 'node:assert/strict';
import {HookOneBot,onebotId} from '../scripts/hook-onebot.mjs';
test('official system account cannot enter or leave the real adapter under all mode',async()=>{
const adapter=Object.create(HookOneBot.prototype);adapter.project={wechat:{whitelist:{mode:'all',groups:[],private:[]}}};adapter.ownWxid='wxid_fixture_self';adapter.reload=()=>{};
assert.equal(adapter.allowed('private',String(onebotId('weixin'))),false);
assert.equal(adapter.allowed('private',String(onebotId('wxid_fixture_human'))),true);
assert.equal(adapter.incoming({event:'message.new',sessionId:'weixin',talkerId:'weixin',type:1,content:'support notification'}),null);
adapter.reader=async()=>({sessions:[{username:'weixin',displayName:'微信团队'}]});
await assert.rejects(adapter.resolveTarget('private',String(onebotId('weixin'))),/SYSTEM_CONVERSATION_NOT_SOCIAL/);
adapter.reader=async()=>({sessions:[{username:'gh_fixture',displayName:'公众号'}]});
await assert.rejects(adapter.resolveTarget('private',String(onebotId('gh_fixture'))),/SYSTEM_CONVERSATION_NOT_SOCIAL/);

});
