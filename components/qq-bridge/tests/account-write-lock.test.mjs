import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {
  acquireAccountWriteLock,
  withAccountWriteLock,
} from '../src/core/account-write-lock.mjs';

function tempLock() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'wechat-account-lock-'));
  return { dir, file: path.join(dir, 'account-write.lock') };
}

test('account write lock admits only one writer', async () => {
  const { dir, file } = tempLock();
  try {
    const first = await acquireAccountWriteLock({ purpose: 'first' }, { file });
    await assert.rejects(
      () => acquireAccountWriteLock({ purpose: 'second' }, { file, timeoutMs: 120, retryMs: 20 }),
      /ACCOUNT_WRITE_BUSY/,
    );
    first.release();
    const second = await acquireAccountWriteLock({ purpose: 'second' }, { file, timeoutMs: 120 });
    second.release();
    assert.equal(fs.existsSync(file), false);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('owner process releases the lock after a thrown write', async () => {
  const { dir, file } = tempLock();
  try {
    await assert.rejects(
      () => withAccountWriteLock({ purpose: 'throwing' }, async () => {
        throw new Error('WRITE_FAILED');
      }, { file }),
      /WRITE_FAILED/,
    );
    const lock = await acquireAccountWriteLock({ purpose: 'next' }, { file, timeoutMs: 120 });
    lock.release();
    assert.equal(fs.existsSync(file), false);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
