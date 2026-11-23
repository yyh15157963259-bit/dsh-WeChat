#!/usr/bin/env node
/**
 * 给 DSH 里的自己和子代理用的最轻微信出口。
 * 直接走 WeChatAgent 的 native Hook（127.0.0.1:30001），不经过 reader/bridge/adapter。
 *
 * 用法：
 *   node tools/wechat-send.mjs "消息内容"
 *   node tools/wechat-send.mjs --to wxid_xxx "消息内容"
 *   echo "消息内容" | node tools/wechat-send.mjs
 *
 * 退出码：0=已被 Hook 接受；1=链路/参数问题；2=微信没登录或没开。
 * 注意：accepted 只代表 Hook 收下了，不等于对方已读；别刷屏（微信侧有限流）。
 */
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import crypto from 'node:crypto';

/** 微信 wxid → OneBot id（与 bridge 的 conversationKey 同一算法）。 */
function onebotId(wxid) {
  const h = crypto.createHash('sha256').update(wxid).digest();
  let n = 0n;
  for (let i = 0; i < 8; i++) n = (n << 8n) | BigInt(h[i]);
  return Number(n % 2147483647n) + 1;
}

const ROOT = process.env.WECHATAGENT_ROOT || 'C:\\Users\\123\\AppData\\Roaming\\WeChatAgent\\workspace';
const OWNER = process.env.WECHAT_OWNER_WXID || '';
const HOOK = process.env.WECHAT_HOOK_URL || 'http://127.0.0.1:30001';
const STATE = process.env.WECHATAGENT_STATE || join(ROOT, 'state');

// Shared social DB + outbox. If the DB cannot be opened, sending still works;
// only the ledger is skipped.
let memory = null;
let outboxId = '';
try {
  const { createSharedMemory } = await import(
    pathToFileURL(join(ROOT, 'components', 'qq-bridge', 'src', 'core', 'shared-memory.js')).href
  );
  memory = createSharedMemory(STATE);
} catch (error) {
  console.error(`wechat-send: 共享记忆不可用，继续发送：${error?.message ?? error}`);
}

function fail(msg, code = 1) {
  try {
    if (outboxId && memory?.socialProfile) memory.socialProfile.finishOutbox(outboxId, { status: 'failed', error: msg });
  } catch {}
  console.error(`wechat-send: ${msg}`);
  process.exit(code);
}

function readToken() {
  const candidates = [
    join(STATE, 'hook', 'wechat-4.1.10.27', 'wechatagent-hook.token'),
    join(STATE, 'hook', 'native-token.txt'),
  ];
  for (const p of candidates) {
    try {
      const t = readFileSync(p, 'utf8').trim();
      if (t) return t;
    } catch {}
  }
  fail('找不到 Hook token（state/hook/...），确认 WeChatAgent 工作目录');
}

async function health(token) {
  const r = await fetch(`${HOOK}/WeChatAgent/health`, {
    headers: { Authorization: `Bearer ${token}` },
    signal: AbortSignal.timeout(4000),
  });
  if (!r.ok) fail(`Hook 健康检查失败 HTTP ${r.status}`, 2);
  return r.json();
}

async function main() {
  const args = process.argv.slice(2);
  let target = OWNER;
  let fast = false;
  let split = false;
  const rest = [];
  for (let i = 0; i < args.length; i++) {
    if (args[i] === '--to') {
      target = args[++i];
      if (!target) fail('--to 后面要跟 wxid');
    } else if (args[i] === '--fast') {
      fast = true;
    } else if (args[i] === '--split') {
      split = true;
    } else {
      rest.push(args[i]);
    }
  }
  let text = rest.join(' ').trim();
  if (!text && !process.stdin.isTTY) {
    text = (await new Promise((resolve) => {
      let buf = '';
      process.stdin.setEncoding('utf8');
      process.stdin.on('data', (c) => (buf += c));
      process.stdin.on('end', () => resolve(buf));
    })).trim();
  }
  if (!text) fail('没有消息内容');
  if (text.length > 16000) fail(`消息太长（${text.length} > 16000）`);
  if (!OWNER && !process.env.WECHAT_TARGET) fail('Set WECHAT_OWNER_WXID or pass --to');
  const {resolveTextTarget}=await import(pathToFileURL(join(ROOT,'tools','resolve-target.mjs')).href);
  target=await resolveTextTarget(target,async(kind,id)=>{
    const {HookOneBot}=await import(pathToFileURL(join(ROOT,'scripts','hook-onebot.mjs')).href);
    return new HookOneBot().resolveTarget(kind,id);
  });

  // 人味延迟：别秒回。基础 0.9s + 每字 40ms，最多 8s，±15% 抖动；--fast 跳过。
  if (!fast) {
    // 人味延迟：有时候秒回，有时候拖着。25% 快、55% 正常、20% 慢。
    const r = Math.random();
    const wait = r < 0.25
      ? 300 + Math.random() * 500
      : r < 0.8
        ? 1200 + Math.random() * 2500
        : 4000 + Math.random() * 5000;
    await new Promise((res) => setTimeout(res, Math.round(wait)));
  }

  const token = readToken();
  const h = await health(token);
  const accounts = h.databaseAccounts || [];
  if (accounts.length !== 1) {
    fail(`微信账号状态不对：databaseAccounts=${JSON.stringify(accounts)}（微信没登录或没开）`, 2);
  }
  const account = accounts[0];

  const parts = split
    ? text.split(/\n\s*\n+/).map((s) => s.trim()).filter(Boolean)
    : [text];

  const targetKey = `wechat:private:${onebotId(target)}`;
  try {
    outboxId = memory?.socialProfile?.beginOutbox({
      channel: 'text', target_key: targetKey,
      payload: { target, parts, mode: split ? 'split' : 'single' },
    }) ?? '';
  } catch (error) {
    console.error(`wechat-send: outbox 记录失败，继续发送：${error?.message ?? error}`);
  }

  const results = [];
  for (const part of parts) {
    if (results.length > 0) {
      // 分条发：像人一条一条敲，间隔短一点，不重走人味延迟。
      // 分条发：像人一条一条敲。2026-10-29 从 350ms 提到 1.2~3.4s——
      // 太密就成了刷屏，手机上对方正往上翻会被一路拽到底。
      await new Promise((res) => setTimeout(res, 1200 + Math.random() * 2200));
    }
    const r = await fetch(`${HOOK}/SendTextMsg`, {
      method: 'POST',
      headers: {
        Authorization: `Bearer ${token}`,
        'X-WeChatAgent-Account': account,
        'Content-Type': 'application/json',
      },
      body: JSON.stringify({ wxidorgid: target, msg: part }),
      signal: AbortSignal.timeout(15000),
    });
    const body = await r.text();
    if (!r.ok || !/"ret"\s*:\s*0/.test(body)) {
      fail(`发送失败 HTTP ${r.status}: ${body}`);
    }
    results.push(JSON.parse(body));
  }
  console.log(JSON.stringify({ ok: true, to: target, account, parts: parts.length, result: results[results.length - 1] }));

  try {
    if (outboxId) memory.socialProfile.finishOutbox(outboxId, { status: 'sent', receipt: JSON.stringify({ parts: parts.length, last: results.at(-1) ?? null }) });
  } catch (error) {
    console.error(`wechat-send: outbox 回执写入失败（消息已发出）：${error?.message ?? error}`);
  }

  // 记进跨聊天共享记忆：让微信那边的机器人知道 DSH 这边主动说过什么。
  try {
    if (!memory) {
      const { createSharedMemory } = await import(
        pathToFileURL(join(ROOT, 'components', 'qq-bridge', 'src', 'core', 'shared-memory.js')).href
      );
      memory = createSharedMemory(STATE);
    }
    const name = target === OWNER ? (process.env.WECHAT_OWNER_NAME || target) : target;
    memory.record(targetKey, name, '', `DSH主动：${text}`);
  } catch (error) {
    console.error(`wechat-send: 记共享记忆失败（消息已发出）：${error?.message ?? error}`);
  }
}

main().catch((e) => fail(e?.message || String(e)));
