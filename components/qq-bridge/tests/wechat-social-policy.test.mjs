import test from 'node:test';import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {isSocialWechatSession,isBlockedWechatTarget,isSocialWechatConversationKey,SYSTEM_WECHAT_USERNAMES} from '../src/core/wechat-social-policy.js';
const idFor=v=>String(createHash('sha256').update(v).digest().readBigUInt64BE(0)%2147483647n+1n);
test('reserved official services are excluded by protocol identity',()=>{
 for(const name of SYSTEM_WECHAT_USERNAMES){assert.equal(isSocialWechatSession(name),false);assert.equal(isBlockedWechatTarget('private',idFor(name)),true);assert.equal(isSocialWechatConversationKey('wechat:private:'+idFor(name)),false);}
});
test('public accounts and verification usernames are not social conversations',()=>{
 for(const name of ['gh_fixture','v3_fixture@stranger','x@chatroom-extra',''])assert.equal(isSocialWechatSession(name),false);
});
test('normal people and group conversations stay allowed',()=>{
 for(const name of ['wxid_fixture_human','ordinary_alias','123@chatroom'])assert.equal(isSocialWechatSession(name),true);
 assert.equal(isSocialWechatConversationKey('wechat:private:'+idFor('wxid_fixture_human')),true);
 assert.equal(isSocialWechatConversationKey('wechat:group:'+idFor('weixin')),true);
});
