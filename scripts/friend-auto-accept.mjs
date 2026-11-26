import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';

// Inbox identities are full SHA-256 values. The existing native request API
// uses lowercase UUID-sized hex IDs. Keep both identities in the host journal.
export const nativeRequestIdFor = inboxId => {
  if (!/^[a-f0-9]{64}$/.test(inboxId)) throw Error('FRIEND_INBOX_ID_INVALID');
  return createHash('sha256').update('friend-accept-v2-v3:' + inboxId).digest('hex').slice(0, 32);
};

const read = file => JSON.parse(fs.readFileSync(file, 'utf8').replace(/^\uFEFF/, ''));
const atomic = (file, data) => {
  const temporary = file + '.' + process.pid + '.tmp';
  const fd = fs.openSync(temporary, 'w', 0o600);
  try { fs.writeFileSync(fd, JSON.stringify(data)); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
  fs.renameSync(temporary, file);
};
export class FriendAutoAccept {
  constructor({ root, account, reader, native, fetch = globalThis.fetch }) {
    Object.assign(this, { root, account, reader, native, fetch });
    this.directory = path.join(root, 'state/friend-requests');
    this.status = { enabled: false, ready: false, lastPoll: 0, pending: 0, confirmed: 0, uncertain: 0, rejected: 0, lastError: '' };
    this.busy = false;
  }
  policy() { return read(path.join(this.root, 'config/wechatagent.json')).wechat.friend_requests ?? {}; }
  async tick() {
    if (this.busy) return;
    this.busy = true;
    try {
      const policy = this.policy();
      this.status.enabled = policy.auto_accept === true;
      if (!this.status.enabled) { this.status.ready = false; return; }
      if (policy.account !== this.account || !Number.isSafeInteger(policy.enabled_since) || policy.enabled_since <= 0)
        throw Error('FRIEND_POLICY_ACCOUNT_INVALID');
      const capability = await this.native('/WeChatAgent/friends/capabilities');
      if (capability.ready !== true || capability.operation !== 'accept_incoming_only') throw Error('FRIEND_NATIVE_NOT_READY');
      const since = policy.enabled_since;
      const inbox = await this.reader('/api/v1/friend-requests?since=' + since);
      if (!inbox.success || inbox.account !== this.account || !Array.isArray(inbox.requests)) throw Error('FRIEND_INBOX_INVALID');
      this.status.ready = true; this.status.lastPoll = Date.now(); this.status.pending = inbox.requests.length;
      fs.mkdirSync(this.directory, { recursive: true });
      // Reconcile reserved requests after restart without repeating an approval.
      for (const file of fs.readdirSync(this.directory).filter(f => /^[a-f0-9]{64}\.json$/.test(f))) {
        const previous = read(path.join(this.directory, file));
        if (!previous.confirmed) await this.reconcile(previous, since);
      }
      for (const candidate of inbox.requests) {
        if (!/^[a-f0-9]{64}$/.test(candidate.requestId) || candidate.account !== this.account ||
            typeof candidate.username !== 'string' || !candidate.username || candidate.username.includes('@') ||
            typeof candidate.verifyUsername !== 'string' || !candidate.verifyUsername.startsWith('v3_') ||
            candidate.verifyUsername.length < 16 || candidate.verifyUsername.length > 256 ||
            !/^v3_[A-Za-z0-9_-]+(?:@stranger)?$/.test(candidate.verifyUsername) ||
            typeof candidate.ticket !== 'string' || candidate.ticket.length < 16 || candidate.ticket.length > 4096 ||
            !Number.isInteger(candidate.scene) || candidate.scene < 0 || candidate.scene > 65535 ||
            !Number.isSafeInteger(candidate.timestamp) || candidate.timestamp < since || candidate.timestamp > Date.now() / 1000 + 300)
          throw Error('FRIEND_CANDIDATE_INVALID');
        const file = path.join(this.directory, candidate.requestId + '.json');
        if (fs.existsSync(file)) continue;
        // Re-read the actual account inbox immediately before reserving a send.
        const fresh = await this.reader('/api/v1/friend-requests?since=' + since);
        if (fresh.account !== this.account || !fresh.requests?.some(r => JSON.stringify(r) === JSON.stringify(candidate))) continue;
        const current = this.policy();
        if (current.auto_accept !== true || current.account !== this.account || current.enabled_since !== since) break;
        const journal = { requestId: candidate.requestId, nativeRequestId: nativeRequestIdFor(candidate.requestId), account: this.account, createdAt: Date.now(),
          phase: 'reserved', confirmed: false, serverAccepted: false, doNotResubmit: true };
        const fd = fs.openSync(file, 'wx', 0o600);
        try { fs.writeFileSync(fd, JSON.stringify(journal)); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
        try {
          const response = await this.native('/WeChatAgent/friends/accept', {
            requestId: journal.nativeRequestId, expectedAccount: this.account,
            username: candidate.verifyUsername, ticket: candidate.ticket, scene: candidate.scene,
          });
          this.bindNative(journal, response); atomic(file, journal);
        } catch { journal.phase = 'uncertain'; journal.error = 'FRIEND_RESULT_UNKNOWN'; atomic(file, journal); }
        await this.reconcile(journal, since);
      }
      const rows = fs.readdirSync(this.directory).filter(f => /^[a-f0-9]{64}\.json$/.test(f)).map(f => read(path.join(this.directory, f)));
      this.status.confirmed = rows.filter(r => r.confirmed).length;
      this.status.uncertain = rows.filter(r => !r.confirmed && r.phase !== 'server_rejected').length;
      this.status.rejected = rows.filter(r => r.phase === 'server_rejected').length;
      this.status.lastError = '';
    } catch { this.status.ready = false; this.status.lastError = 'FRIEND_POLL_OR_NATIVE_UNAVAILABLE'; }
    finally { this.busy = false; }
  }
  bindNative(journal, response) {
    const nativeId = journal.nativeRequestId ?? journal.requestId;
    if (response.requestId !== nativeId || response.account !== this.account || response.binding?.operation !== 'accept_incoming_friend')
      throw Error('FRIEND_RECEIPT_BINDING_INVALID');
    journal.native = response;
    journal.serverAccepted = response.serverAccepted === true && response.proof?.nativeCalls === 1 &&
      response.proof?.transportType === 0 && response.proof?.transportCode === 0 && response.proof?.serverRet === 0 &&
      response.proof?.stockSuccess === true && response.proof?.opcode === 3 &&
      /^[a-f0-9]{64}$/.test(response.proof?.responseSha256 ?? '');
    journal.phase = journal.serverAccepted ? 'awaiting_contact' : 'uncertain';
    if (response.proof?.source === 'direct_original_verifyuser_response' && response.proof?.nativeCalls === 1 &&
        response.proof?.transportType === 0 && Number.isInteger(response.proof?.serverRet) && response.proof.serverRet < 0 &&
        response.proof?.stockSuccess === false && response.proof?.stockCode === response.proof.serverRet &&
        response.proof?.transportCode === response.proof.serverRet && /^[a-f0-9]{64}$/.test(response.proof?.responseSha256 ?? ''))
      journal.phase = 'server_rejected';
  }
  async reconcile(journal, since) {
    if (journal.account !== this.account || !/^[a-f0-9]{64}$/.test(journal.requestId)) throw Error('FRIEND_JOURNAL_INVALID');
    try {
      if (!journal.serverAccepted) this.bindNative(journal, await this.native('/WeChatAgent/friends/result', {
        requestId: journal.nativeRequestId ?? journal.requestId, expectedAccount: this.account,
      }));
      if (journal.serverAccepted) {
        const contact = await this.reader('/api/v1/friend-requests/' + journal.requestId + '?since=' + since);
        if (contact.success === true && contact.account === this.account && contact.requestId === journal.requestId &&
            contact.currentFriend === true && contact.contactState?.[0] === 1 && (contact.contactState?.[1] & 1) && contact.contactState?.[2] === 0) {
          journal.confirmed = true; journal.phase = 'confirmed'; journal.contactProof = contact; journal.confirmedAt = Date.now();
        }
      }
      atomic(path.join(this.directory, journal.requestId + '.json'), journal);
    } catch { /* Keep the original once-only reservation. Poll read-only later. */ }
  }
  start() { this.timer = setInterval(() => void this.tick(), 15000); this.timer.unref(); void this.tick(); }
  stop() { clearInterval(this.timer); }
}
