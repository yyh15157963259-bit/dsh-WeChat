import fs from 'node:fs';
import path from 'node:path';

export const DEFAULT_ACCOUNT_WRITE_LOCK = path.join(
  process.env.WECHATAGENT_STATE || path.join(process.cwd(), 'state'),
  'account-write.lock',
);

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function lockFile(options = {}) {
  return path.resolve(options.file ?? process.env.WECHAT_ACCOUNT_WRITE_LOCK ?? DEFAULT_ACCOUNT_WRITE_LOCK);
}

function staleLock(file, leaseMs) {
  let stat;
  try {
    stat = fs.statSync(file);
  } catch (error) {
    if (error.code === 'ENOENT') return true;
    throw error;
  }
  if (Date.now() - stat.mtimeMs > leaseMs) return true;
  try {
    const held = JSON.parse(fs.readFileSync(file, 'utf8'));
    const pid = Number(held.pid);
    if (!Number.isSafeInteger(pid) || pid < 1) return false;
    try {
      process.kill(pid, 0);
      return false;
    } catch (error) {
      return error.code === 'ESRCH';
    }
  } catch {
    return Date.now() - stat.mtimeMs > Math.min(leaseMs, 5000);
  }
}

function removeStale(file, leaseMs) {
  if (!staleLock(file, leaseMs)) return false;
  try {
    fs.unlinkSync(file);
    return true;
  } catch (error) {
    if (error.code === 'ENOENT') return true;
    return false;
  }
}

export async function acquireAccountWriteLock(meta = {}, options = {}) {
  const file = lockFile(options);
  const timeoutMs = Number(options.timeoutMs ?? 10000);
  const leaseMs = Number(options.leaseMs ?? 30000);
  const retryMs = Number(options.retryMs ?? 100);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  const deadline = Date.now() + timeoutMs;
  let descriptor;
  while (descriptor === undefined) {
    removeStale(file, leaseMs);
    try {
      descriptor = fs.openSync(file, 'wx', 0o600);
    } catch (error) {
      if (error.code !== 'EEXIST') throw error;
      if (Date.now() >= deadline) {
        throw Object.assign(new Error('ACCOUNT_WRITE_BUSY'), {
          code: 'ACCOUNT_WRITE_BUSY',
          lockFile: file,
        });
      }
      await sleep(Math.max(20, retryMs));
    }
  }
  const record = {
    version: 1,
    pid: process.pid,
    acquiredAt: new Date().toISOString(),
    leaseExpiresAt: new Date(Date.now() + leaseMs).toISOString(),
    owner: String(meta.owner ?? ''),
    purpose: String(meta.purpose ?? 'wechat-write'),
    requestId: String(meta.requestId ?? ''),
    account: String(meta.account ?? ''),
  };
  try {
    fs.writeFileSync(descriptor, JSON.stringify(record), { encoding: 'utf8' });
  } catch (error) {
    fs.closeSync(descriptor);
    try {
      fs.unlinkSync(file);
    } catch {}
    throw error;
  }
  fs.closeSync(descriptor);
  let released = false;
  return {
    file,
    record,
    release() {
      if (released) return;
      released = true;
      try {
        const held = JSON.parse(fs.readFileSync(file, 'utf8'));
        if (Number(held.pid) === process.pid && held.acquiredAt === record.acquiredAt) fs.unlinkSync(file);
      } catch {}
    },
  };
}

export async function withAccountWriteLock(meta, action, options = {}) {
  const lock = await acquireAccountWriteLock(meta, options);
  try {
    return await action();
  } finally {
    lock.release();
  }
}
