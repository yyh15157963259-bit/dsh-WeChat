import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { HookOneBot } from '../../../scripts/hook-onebot.mjs';

test('HookOneBot serializes native account writes', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'wechat-hook-lock-'));
  const previousLock = process.env.WECHAT_ACCOUNT_WRITE_LOCK;
  process.env.WECHAT_ACCOUNT_WRITE_LOCK = path.join(dir, 'account-write.lock');
  fs.mkdirSync(path.join(dir, 'config'), { recursive: true });
  fs.mkdirSync(path.join(dir, 'state', 'hook'), { recursive: true });
  fs.writeFileSync(path.join(dir, 'config', 'wechatagent.json'), JSON.stringify({
    runtime: { sender: 'wechat-hook', weflowMode: 'nt' },
    hook: { baseUrl: 'http://127.0.0.1:30001', requestTimeoutMs: 5000 },
    wechat: { whitelist: { groups: [], private: [] } },
  }));
  fs.writeFileSync(path.join(dir, 'state', 'wechat-io-config.json'), JSON.stringify({
    reader_base_url: 'http://127.0.0.1:5031',
    reader_token: 'fixture',
  }));
  fs.writeFileSync(path.join(dir, 'state', 'hook', 'native-token.txt'), 'a'.repeat(64));
  let active = 0;
  let maxActive = 0;
  const server = http.createServer(async (req, res) => {
    active++;
    maxActive = Math.max(maxActive, active);
    await new Promise((resolve) => setTimeout(resolve, 120));
    res.writeHead(200, { 'content-type': 'application/json' });
    res.end(JSON.stringify({ success: true, ret: 0 }));
    active--;
  });
  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  try {
    const bot = new HookOneBot({ directory: dir });
    bot.hook = { ...bot.hook, baseUrl: `http://127.0.0.1:${server.address().port}`, requestTimeoutMs: 5000 };
    bot.nativeToken = 'fixture';
    await Promise.all([
      bot.native('/SendTextMsg', { wxidorgid: 'wxid_fixture', msg: 'one' }, 'account_fixture'),
      bot.native('/SendTextMsg', { wxidorgid: 'wxid_fixture', msg: 'two' }, 'account_fixture'),
    ]);
    assert.equal(maxActive, 1);
    assert.equal(fs.existsSync(process.env.WECHAT_ACCOUNT_WRITE_LOCK), false);
  } finally {
    if (previousLock === undefined) delete process.env.WECHAT_ACCOUNT_WRITE_LOCK;
    else process.env.WECHAT_ACCOUNT_WRITE_LOCK = previousLock;
    await new Promise((resolve) => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
