import test from 'node:test';
import assert from 'node:assert/strict';
import {
  allowsConversation,
  normalizeWhitelistMode,
  whitelistSummary,
} from '../src/core/whitelist-policy.js';

test('all mode admits every valid private chat and group', () => {
  const whitelist = { mode: 'all', private: ['11'], groups: ['22'] };
  assert.equal(allowsConversation(whitelist, 'private', '999'), true);
  assert.equal(allowsConversation(whitelist, 'group', 888), true);
  assert.deepEqual(whitelistSummary(whitelist), {
    mode: 'all',
    privateCount: 1,
    groupCount: 1,
    allPrivate: true,
    allGroups: true,
  });
});

test('explicit mode keeps the fixed allowlist', () => {
  const whitelist = { mode: 'explicit', private: ['11'], groups: ['22'] };
  assert.equal(allowsConversation(whitelist, 'private', '11'), true);
  assert.equal(allowsConversation(whitelist, 'private', '12'), false);
  assert.equal(allowsConversation(whitelist, 'group', '22'), true);
});

test('none mode and invalid IDs are rejected', () => {
  assert.equal(allowsConversation({ mode: 'none' }, 'private', '11'), false);
  assert.equal(allowsConversation({ mode: 'all' }, 'private', ''), false);
  assert.equal(allowsConversation({ mode: 'all' }, 'group', 'abc'), false);
  assert.equal(normalizeWhitelistMode({ mode: 'unexpected' }), 'explicit');
});
