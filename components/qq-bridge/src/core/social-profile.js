// Per-contact social profile store (2026-10-30).
//
// Lives in the same social-memory.sqlite as turns/facts/episodes. Adds
// contacts, traits, events, affinity history, and Moments comments. It never
// sends anything and never reads another contact's profile into a prompt.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

const clean = (s, n = 2000) => String(s ?? '').replace(/\u0000/g, '').trim().slice(0, n);
const oneLine = (s, n = 300) => clean(s, n * 2).replace(/\s+/g, ' ').slice(0, n);
const hash = s => crypto.createHash('sha256').update(String(s)).digest('hex');
const clock = t => new Date(t).toLocaleString('zh-CN', { timeZone: 'Asia/Shanghai', hour12: false });
const day = t => new Date(t + 8 * 3600000).toISOString().slice(0, 10);
const clamp = (n, min, max) => Math.min(max, Math.max(min, Number(n) || 0));
const KEY = /^wechat:(private|group):\d+$/;

function withTx(db, fn) {
  db.exec('BEGIN IMMEDIATE');
  try { const result = fn(); db.exec('COMMIT'); return result; }
  catch (error) { try { db.exec('ROLLBACK'); } catch {} throw error; }
}

function readJson(file, fallback = null) {
  try { return JSON.parse(fs.readFileSync(file, 'utf8').replace(/^\uFEFF/, '')); }
  catch { return fallback; }
}

function contactKeyForNumeric(id) {
  return /^\d+$/.test(String(id)) ? `wechat:private:${id}` : '';
}

function affinityBand(score) {
  if (score <= 20) return '疏远';
  if (score <= 40) return '客气';
  if (score <= 60) return '平常';
  if (score <= 80) return '熟';
  return '亲近';
}

/**
 * @param {{db: import('node:sqlite').DatabaseSync, stateDir: string, ownerId?: string, ownerName?: string}} options
 */
export function createSocialProfile({ db, stateDir, log = () => {} }) {
  const ownerConfig = (() => {
    try {
      const cfg = readJson(path.join(stateDir, 'bridge-config.json'), {});
      return cfg.platforms?.wechat?.relationships?.owner ?? cfg.wechat?.relationships?.owner ?? null;
    } catch { return null; }
  })();
  const ownerId = String(ownerConfig?.id ?? '');
  const ownerName = clean(ownerConfig?.name ?? '主人', 80);
  const bigfishRoot = process.env.BIGFISH_ROOT || '';
  const drawerDir = process.env.BIGFISH_DRAWER_DIR || path.join(bigfishRoot, 'drawer');
  const wechatIdsFile = process.env.BIGFISH_WECHAT_IDS_FILE || path.join(drawerDir, 'wechat-ids.json');
  const impressionsFile = process.env.BIGFISH_IMPRESSIONS_FILE || path.join(drawerDir, 'impressions.json');
  const affinityFile = process.env.BIGFISH_AFFINITY_FILE || path.join(bigfishRoot, 'state', 'wechat-affinity.json');

  function ensureSchema() {
    db.exec(`CREATE TABLE IF NOT EXISTS contacts (
      key TEXT PRIMARY KEY,
      numeric_id TEXT NOT NULL DEFAULT '',
      wxid TEXT NOT NULL DEFAULT '',
      name TEXT NOT NULL DEFAULT '',
      kind TEXT NOT NULL DEFAULT '',
      stage TEXT NOT NULL DEFAULT '',
      impression TEXT NOT NULL DEFAULT '',
      affinity INTEGER NOT NULL DEFAULT 50,
      affinity_reason TEXT NOT NULL DEFAULT '',
      first_seen_at INTEGER NOT NULL DEFAULT 0,
      last_seen_at INTEGER NOT NULL DEFAULT 0,
      updated_at INTEGER NOT NULL DEFAULT 0,
      source TEXT NOT NULL DEFAULT '',
      notes TEXT NOT NULL DEFAULT ''
    );
    CREATE TABLE IF NOT EXISTS contact_traits (
      id TEXT PRIMARY KEY,
      contact_key TEXT NOT NULL,
      trait_key TEXT NOT NULL,
      value TEXT NOT NULL,
      confidence REAL NOT NULL DEFAULT 0.5,
      status TEXT NOT NULL DEFAULT 'active',
      source TEXT NOT NULL,
      source_quote TEXT NOT NULL DEFAULT '',
      source_turn_ids TEXT NOT NULL DEFAULT '[]',
      first_seen_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL,
      supersedes TEXT,
      superseded_by TEXT
    );
    CREATE UNIQUE INDEX IF NOT EXISTS contact_traits_active ON contact_traits(contact_key,trait_key) WHERE status='active';
    CREATE TABLE IF NOT EXISTS contact_events (
      id TEXT PRIMARY KEY,
      contact_key TEXT NOT NULL,
      type TEXT NOT NULL,
      summary TEXT NOT NULL,
      detail TEXT NOT NULL DEFAULT '',
      source TEXT NOT NULL,
      source_ref TEXT NOT NULL DEFAULT '',
      occurred_at INTEGER NOT NULL,
      created_at INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS contact_events_time ON contact_events(contact_key,occurred_at);
    CREATE TABLE IF NOT EXISTS affinity_events (
      id TEXT PRIMARY KEY,
      contact_key TEXT NOT NULL,
      delta INTEGER NOT NULL,
      score_before INTEGER NOT NULL,
      score_after INTEGER NOT NULL,
      reason TEXT NOT NULL,
      source TEXT NOT NULL,
      source_ref TEXT NOT NULL DEFAULT '',
      created_at INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS affinity_events_time ON affinity_events(contact_key,created_at);
    CREATE TABLE IF NOT EXISTS sns_comments (
      id TEXT PRIMARY KEY,
      post_id TEXT NOT NULL,
      comment_id TEXT NOT NULL,
      author_id TEXT NOT NULL,
      author_name TEXT NOT NULL,
      content TEXT NOT NULL,
      created_at INTEGER NOT NULL,
      deleted INTEGER NOT NULL DEFAULT 0,
      status TEXT NOT NULL DEFAULT 'new',
      reply_text TEXT NOT NULL DEFAULT '',
      reply_status TEXT NOT NULL DEFAULT 'not_sent',
      reply_ref TEXT NOT NULL DEFAULT '',
      updated_at INTEGER NOT NULL
    );
    CREATE UNIQUE INDEX IF NOT EXISTS sns_comments_unique ON sns_comments(post_id,comment_id);
    CREATE TABLE IF NOT EXISTS outbox (
      id TEXT PRIMARY KEY,
      channel TEXT NOT NULL,
      target_key TEXT NOT NULL,
      payload TEXT NOT NULL DEFAULT '{}',
      status TEXT NOT NULL DEFAULT 'sending',
      attempts INTEGER NOT NULL DEFAULT 0,
      receipt TEXT NOT NULL DEFAULT '',
      error TEXT NOT NULL DEFAULT '',
      request_id TEXT NOT NULL DEFAULT '',
      created_at INTEGER NOT NULL,
      updated_at INTEGER NOT NULL
    );
    CREATE INDEX IF NOT EXISTS outbox_time ON outbox(created_at);
    CREATE INDEX IF NOT EXISTS outbox_status ON outbox(status);`);
  }

  function getContact(key) {
    if (!KEY.test(String(key))) return null;
    return db.prepare('SELECT * FROM contacts WHERE key=?').get(String(key)) ?? null;
  }

  function contactNameFromTurns(key) {
    try {
      const row = db.prepare('SELECT conversation_name FROM turns WHERE conversation_key=? ORDER BY timestamp DESC LIMIT 1').get(key);
      const name = clean(row?.conversation_name, 80);
      return /^\d+$/.test(name) || /^wxid_/i.test(name) ? '' : name;
    } catch { return ''; }
  }

  function inferKind(key) {
    if (key === contactKeyForNumeric(ownerId)) return 'owner';
    return key.startsWith('wechat:group:') ? 'group' : 'friend';
  }

  function upsertContact(input = {}) {
    const key = clean(input.key, 200);
    if (!KEY.test(key)) return null;
    const now = Date.now();
    const existing = getContact(key);
    const numeric = clean(input.numeric_id ?? key.split(':')[2], 40);
    const kind = clean(input.kind ?? inferKind(key), 20) || inferKind(key);
    const name = clean(input.name, 80) || (key === contactKeyForNumeric(ownerId) ? ownerName : contactNameFromTurns(key)) || numeric;
    const stage = clean(input.stage, 40) || (kind === 'owner' ? '主人' : kind === 'group' ? '群' : '认识');
    const impression = clean(input.impression, 600);
    const score = kind === 'owner' ? 100 : clamp(input.affinity ?? existing?.affinity ?? 50, 0, 100);
    const notes = clean(input.notes, 2000);
    const wxid = clean(input.wxid, 120);
    const source = clean(input.source ?? 'seed', 80);
    if (!existing) {
      db.prepare(`INSERT INTO contacts
        (key,numeric_id,wxid,name,kind,stage,impression,affinity,affinity_reason,first_seen_at,last_seen_at,updated_at,source,notes)
        VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)`).run(key, numeric, wxid, name, kind, stage, impression, score,
        clean(input.affinity_reason, 300), now, now, now, source, notes);
      return getContact(key);
    }
    const next = {
      numeric_id: existing.numeric_id || numeric,
      wxid: existing.wxid || wxid,
      name: ['', 'wxid_', '未命名'].some(prefix => existing.name === prefix || existing.name.startsWith('wxid_')) ? name : existing.name || name,
      kind: existing.kind || kind,
      stage: existing.stage || stage,
      impression: existing.impression || impression,
      affinity: existing.kind === 'owner' ? 100 : existing.affinity ?? score,
      affinity_reason: existing.affinity_reason || clean(input.affinity_reason, 300),
      notes: existing.notes || notes,
      source: existing.source || source,
      updated_at: now,
    };
    db.prepare(`UPDATE contacts SET numeric_id=?,wxid=?,name=?,kind=?,stage=?,impression=?,affinity=?,affinity_reason=?,notes=?,source=?,updated_at=?
      WHERE key=?`).run(next.numeric_id, next.wxid, next.name, next.kind, next.stage, next.impression, next.affinity,
      next.affinity_reason, next.notes, next.source, next.updated_at, key);
    return getContact(key);
  }

  function addTrait(key, trait = {}, ctx = {}) {
    if (!KEY.test(String(key))) return null;
    const value = clean(trait.value, 300);
    if (!value) return null;
    const traitKey = clean(trait.key ?? trait.trait_key, 120) || `trait.${hash(value).slice(0, 12)}`;
    const confidence = clamp(trait.confidence ?? 0.6, 0, 1);
    const now = Date.now();
    const timestamp = Number(trait.source_timestamp ?? ctx.timestamp) || now;
    const active = db.prepare('SELECT * FROM contact_traits WHERE contact_key=? AND trait_key=? AND status=?').get(key, traitKey, 'active');
    return withTx(db, () => {
      if (active) {
        if (oneLine(active.value) === oneLine(value)) {
          db.prepare('UPDATE contact_traits SET confidence=?,updated_at=?,source_turn_ids=? WHERE id=?')
            .run(Math.max(active.confidence, confidence), now, JSON.stringify(Array.isArray(ctx.turnIds) ? ctx.turnIds.slice(-20) : []), active.id);
          return { action: 'confirmed', id: active.id };
        }
        if (timestamp < Number(active.first_seen_at)) return { action: 'stale', id: active.id };
        const id = hash(JSON.stringify(['trait', key, traitKey, value, timestamp]));
        db.prepare("UPDATE contact_traits SET status='superseded',superseded_by=?,updated_at=? WHERE id=?").run(id, now, active.id);
        db.prepare(`INSERT INTO contact_traits
          (id,contact_key,trait_key,value,confidence,status,source,source_quote,source_turn_ids,first_seen_at,updated_at,supersedes,superseded_by)
          VALUES (?,?,?,?,?,?,?,?,?,?,?,?,NULL)`).run(id, key, traitKey, value, confidence, 'active',
          clean(trait.source ?? ctx.source ?? 'model', 60), clean(trait.quote, 300),
          JSON.stringify(Array.isArray(ctx.turnIds) ? ctx.turnIds.slice(-20) : []), timestamp, now, active.id);
        return { action: 'updated', id };
      }
      const id = hash(JSON.stringify(['trait', key, traitKey, value, timestamp]));
      db.prepare(`INSERT OR IGNORE INTO contact_traits
        (id,contact_key,trait_key,value,confidence,status,source,source_quote,source_turn_ids,first_seen_at,updated_at,supersedes,superseded_by)
        VALUES (?,?,?,?,?,?,?,?,?,?,?,NULL,NULL)`).run(id, key, traitKey, value, confidence, 'active',
        clean(trait.source ?? ctx.source ?? 'model', 60), clean(trait.quote, 300),
        JSON.stringify(Array.isArray(ctx.turnIds) ? ctx.turnIds.slice(-20) : []), timestamp, now);
      return { action: 'created', id };
    });
  }

  function recordEvent(key, event = {}) {
    if (!KEY.test(String(key))) return null;
    const summary = clean(event.summary, 500);
    if (!summary) return null;
    const occurred = Number(event.occurred_at ?? event.timestamp) || Date.now();
    const id = clean(event.id, 80) || hash(JSON.stringify([key, event.type, summary, occurred]));
    db.prepare(`INSERT OR IGNORE INTO contact_events
      (id,contact_key,type,summary,detail,source,source_ref,occurred_at,created_at)
      VALUES (?,?,?,?,?,?,?,?,?)`).run(id, key, clean(event.type ?? 'event', 40), summary,
      clean(event.detail, 1000), clean(event.source ?? 'system', 60), clean(event.source_ref, 200), occurred, Date.now());
    db.prepare('UPDATE contacts SET last_seen_at=?,updated_at=? WHERE key=? AND last_seen_at<?')
      .run(occurred, Date.now(), key, occurred);
    return id;
  }

  function adjustAffinity(key, delta, reason, sourceRef = '', source = 'model') {
    const contact = getContact(key);
    if (!contact || contact.kind === 'owner') return null;
    const numericDelta = clamp(Math.trunc(Number(delta) || 0), -3, 3);
    const why = clean(reason, 300);
    if (!numericDelta || !why) return null;
    const today = day(Date.now());
    const daily = db.prepare("SELECT COALESCE(SUM(delta),0) AS n FROM affinity_events WHERE contact_key=? AND created_at>=?")
      .get(key, Date.now() - 24 * 3600 * 1000)?.n ?? 0;
    const bounded = clamp(numericDelta, -8 - daily, 8 - daily);
    if (!bounded) return null;
    const before = Number(contact.affinity) || 50;
    const after = clamp(before + bounded, 0, 100);
    const id = hash(JSON.stringify(['affinity', key, bounded, why, Date.now()]));
    return withTx(db, () => {
      db.prepare(`INSERT INTO affinity_events (id,contact_key,delta,score_before,score_after,reason,source,source_ref,created_at)
        VALUES (?,?,?,?,?,?,?,?,?)`).run(id, key, bounded, before, after, why, clean(source, 60), clean(sourceRef, 200), Date.now());
      db.prepare('UPDATE contacts SET affinity=?,affinity_reason=?,updated_at=? WHERE key=?').run(after, why, Date.now(), key);
      return { id, delta: bounded, before, after, band: affinityBand(after) };
    });
  }

  function setImpression(key, text) {
    const value = clean(text, 600);
    if (!KEY.test(String(key)) || !value) return null;
    db.prepare('UPDATE contacts SET impression=?,updated_at=? WHERE key=?').run(value, Date.now(), key);
    return value;
  }

  function seedContacts() {
    if (db.prepare("SELECT 1 FROM metadata WHERE key='social-profile-seed-v1'").get()) return;
    const ids = readJson(wechatIdsFile, {});
    const impressions = readJson(impressionsFile, {});
    const affinity = readJson(affinityFile, {});
    const groups = new Set();
    for (const [id, info] of Object.entries(impressions.people ?? {})) {
      const key = id === ownerId ? contactKeyForNumeric(ownerId) : contactKeyForNumeric(id);
      const mapped = ids[id] ?? {};
      const contact = upsertContact({
        key,
        numeric_id: id,
        wxid: mapped.wxid,
        name: info.name ?? mapped.name,
        kind: id === ownerId ? 'owner' : 'friend',
        stage: id === ownerId ? '主人' : (info.kind === 'friend' ? '认识' : ''),
        impression: oneLine([info.observed, info.current, info.last_topic].filter(Boolean).join('；'), 500),
        notes: oneLine([info.rule, info.todo].filter(Boolean).join('；'), 800),
        source: 'seed:impressions',
      });
      let n = 0;
      for (const pref of Array.isArray(info.prefers) ? info.prefers : []) addTrait(key, { key: `seed.pref.${n++}`, value: pref, confidence: 0.8, source: 'seed:impressions' });
      for (const trigger of Array.isArray(info.triggers) ? info.triggers : []) addTrait(key, { key: `seed.trigger.${n++}`, value: trigger, confidence: 0.8, source: 'seed:impressions' });
      if (contact) groups.add(key);
    }
    for (const [id, info] of Object.entries(impressions.group ?? {})) {
      const key = `wechat:group:${id}`;
      const mapped = ids[id] ?? {};
      upsertContact({
        key, numeric_id: id, wxid: mapped.wxid, name: info.name ?? mapped.name,
        kind: 'group', stage: '群',
        impression: oneLine([info.observed, info.rule].filter(Boolean).join('；'), 500),
        notes: info.rule ? oneLine(info.rule, 500) : '', source: 'seed:impressions',
      });
      groups.add(key);
    }
    for (const [key, info] of Object.entries(affinity.entries ?? {})) {
      if (!KEY.test(key)) continue;
      const existing = getContact(key);
      if (!existing) upsertContact({ key, name: info.name, source: 'seed:affinity' });
      if (existing?.kind === 'owner') continue;
      if (Number.isFinite(info.score)) db.prepare('UPDATE contacts SET affinity=?,affinity_reason=?,updated_at=? WHERE key=?')
        .run(clamp(info.score, 0, 100), clean(info.note, 300), Date.now(), key);
      if (info.note) addTrait(key, { key: 'seed.affinity.note', value: info.note, confidence: 0.6, source: 'seed:affinity' });
    }
    try {
      const cfg = readJson(path.join(stateDir, 'bridge-config.json'), {});
      const wechat = cfg.platforms?.wechat ?? cfg.wechat ?? {};
      for (const id of wechat.whitelist?.private ?? []) {
        if (String(id) === ownerId) continue;
        const key = contactKeyForNumeric(id);
        if (!getContact(key)) upsertContact({ key, numeric_id: String(id), name: ids[id]?.name, wxid: ids[id]?.wxid, source: 'seed:whitelist' });
      }
      for (const id of wechat.whitelist?.groups ?? []) {
        const key = `wechat:group:${id}`;
        if (!getContact(key)) upsertContact({ key, numeric_id: String(id), name: contactNameFromTurns(key) || ids[id]?.name, kind: 'group', stage: '群', source: 'seed:whitelist' });
      }
    } catch {}
    db.prepare("INSERT OR REPLACE INTO metadata VALUES ('social-profile-seed-v1',?)").run(JSON.stringify({ at: new Date().toISOString() }));
  }

  function applyContactExtraction(key, contact, ctx = {}) {
    if (!KEY.test(String(key)) || !contact || typeof contact !== 'object') return null;
    const existing = getContact(key) ?? upsertContact({ key });
    if (!existing) return null;
    const turnIds = Array.isArray(ctx.turnIds) ? ctx.turnIds.slice(-20) : [];
    const timestamp = Number(ctx.timestamp) || Date.now();
    let traits = 0;
    for (const item of Array.isArray(contact.traits) ? contact.traits : []) {
      if (!item || typeof item !== 'object' || !item.value) continue;
      const result = addTrait(key, { ...item, source: 'model', source_timestamp: timestamp }, { ...ctx, turnIds });
      if (result && ['created', 'updated', 'confirmed'].includes(result.action)) traits++;
    }
    if (existing.kind !== 'owner') {
      const delta = Number(contact.affinity_delta);
      const reason = contact.affinity_reason ?? contact.reason;
      if (Number.isFinite(delta) && delta && reason) {
        adjustAffinity(key, delta, reason, turnIds[0] ?? '', 'model');
      }
      if (contact.stage && /^(陌生|认识|熟悉|亲近|紧张|疏远)$/.test(String(contact.stage))) {
        db.prepare('UPDATE contacts SET stage=?,updated_at=? WHERE key=?').run(String(contact.stage), Date.now(), key);
      }
      if (contact.impression) setImpression(key, contact.impression);
      if (contact.name && existing.source?.startsWith('seed')) {
        // Do not rename a contact from a model guess; only keep a note.
        recordEvent(key, { type: 'name_hint', summary: `对方可能叫 ${clean(contact.name, 40)}`, source: 'model', source_ref: turnIds[0] ?? '', occurred_at: timestamp });
      }
    }
    if (traits || contact.impression || contact.affinity_delta) {
      recordEvent(key, { type: 'observation', summary: oneLine(contact.impression ?? contact.affinity_reason ?? '更新了印象', 300), source: 'model', source_ref: turnIds[0] ?? '', occurred_at: timestamp });
    }
    return { traits };
  }

  function recordComment(comment = {}) {
    const postId = clean(comment.post_id ?? comment.postId, 80);
    const commentId = clean(comment.comment_id ?? comment.commentId, 80);
    const rawAuthor = clean(comment.author_id ?? comment.from_username ?? comment.authorId, 80);
    if (!postId || !commentId || !rawAuthor) return null;
    const wxidMap = readJson(wechatIdsFile, {});
    const numericAuthor = Object.entries(wxidMap).find(([, info]) => String(info?.wxid) === rawAuthor)?.[0] ?? rawAuthor;
    const authorId = clean(numericAuthor, 80);
    const authorName = clean(comment.author_name ?? comment.from_name ?? comment.authorName, 80) || authorId;
    const key = contactKeyForNumeric(authorId);
    if (KEY.test(key) && !getContact(key)) upsertContact({ key, numeric_id: authorId, name: authorName, source: 'sns-comment' });
    const content = clean(comment.content, 1000);
    const rawTime = Number(comment.created_at ?? comment.create_time) || 0;
    const created = rawTime > 0 && rawTime < 1e12 ? rawTime * 1000 : rawTime || Date.now();
    const id = hash(JSON.stringify([postId, commentId]));
    db.prepare(`INSERT INTO sns_comments (id,post_id,comment_id,author_id,author_name,content,created_at,deleted,status,updated_at)
      VALUES (?,?,?,?,?,?,?,?,?,?)
      ON CONFLICT(post_id,comment_id) DO UPDATE SET author_id=excluded.author_id,author_name=excluded.author_name,content=excluded.content,deleted=excluded.deleted,updated_at=excluded.updated_at`)
      .run(id, postId, commentId, authorId, authorName, content, created, comment.deleted ? 1 : 0, comment.status ?? 'new', Date.now());
    if (!comment.deleted) recordEvent(key, { id: hash('sns-event:' + id), type: 'moment_comment', summary: `评论了朋友圈：${oneLine(content || '[表情]', 160)}`, detail: postId, source: 'sns-cache', source_ref: `post:${postId}:comment:${commentId}`, occurred_at: created });
    return id;
  }

  function listComments({ status = '', limit = 50 } = {}) {
    const rows = status
      ? db.prepare('SELECT * FROM sns_comments WHERE status=? ORDER BY created_at DESC LIMIT ?').all(status, clamp(limit, 1, 200))
      : db.prepare('SELECT * FROM sns_comments ORDER BY created_at DESC LIMIT ?').all(clamp(limit, 1, 200));
    return rows;
  }

  function listContacts() {
    return db.prepare('SELECT * FROM contacts ORDER BY kind,key').all();
  }

  // Draft only. There is no verified comment-reply transport yet; never mark
  // this as sent and never call it from a send path.
  function draftCommentReply({ postId, commentId, postContent = '' } = {}) {
    const row = db.prepare('SELECT * FROM sns_comments WHERE post_id=? AND comment_id=?').get(String(postId), String(commentId));
    if (!row) return null;
    // Generation belongs to the existing native-persona model path, never a
    // keyword/template persona. This inspection API cannot run it, and there is
    // still no verified comment-reply transport.
    return { ...row, reply_text: '', reply_status: 'model_generation_required',
      transport: 'blocked_no_verified_transport' };
  }

  function contextBlock(key, { budget = 900 } = {}) {
    const contact = getContact(key);
    if (!contact) return '';
    const traits = db.prepare("SELECT value FROM contact_traits WHERE contact_key=? AND status='active' ORDER BY updated_at DESC LIMIT 8").all(key);
    const events = db.prepare('SELECT type,summary,occurred_at FROM contact_events WHERE contact_key=? ORDER BY occurred_at DESC LIMIT 3').all(key);
    const episodes = db.prepare('SELECT title,summary,ended_at FROM episodes WHERE conversation_key=? ORDER BY ended_at DESC LIMIT 2').all(key);
    const isOwner = contact.kind === 'owner';
    const isGroup = contact.kind === 'group';
    const title = isGroup ? `【群印象｜${contact.name}】` : isOwner ? `【主人印象｜${contact.name}｜专属关系】` : `【好友印象｜${contact.name}｜${contact.stage || '认识'}｜好感 ${contact.affinity}/100（${affinityBand(contact.affinity)}）】`;
    const lines = [title];
    if (contact.impression) lines.push(`- 印象：${oneLine(contact.impression, 300)}`);
    if (traits.length) lines.push(`- 观察：${traits.map(row => oneLine(row.value, 90)).join('；')}`);
    if (contact.notes) lines.push(`- 注意：${oneLine(contact.notes, 240)}`);
    for (const event of events) lines.push(`- 经历：${clock(event.occurred_at).slice(0, 10)} ${oneLine(event.summary, 160)}`);
    for (const episode of episodes) lines.push(`- 事件：${clock(episode.ended_at).slice(0, 10)} ${oneLine(episode.title, 40)}：${oneLine(episode.summary, 180)}`);
    let text = lines.join('\n');
    if (text.length > budget) text = text.slice(0, budget - 20) + '\n[印象已截断]';
    return text + '\n';
  }

  function beginOutbox({ channel = 'text', target_key = '', payload = {}, request_id = '' } = {}) {
    const id = crypto.randomUUID();
    const now = Date.now();
    const body = JSON.stringify(payload ?? {}).slice(0, 12000);
    db.prepare(`INSERT INTO outbox (id,channel,target_key,payload,status,attempts,receipt,error,request_id,created_at,updated_at)
      VALUES (?,?,?,?,?,?,?,?,?,?,?)`).run(id, clean(channel, 30) || 'text', clean(target_key, 200), body,
      'sending', 0, '', '', clean(request_id, 100), now, now);
    return id;
  }

  function finishOutbox(id, { status = 'sent', receipt = '', error = '' } = {}) {
    const allowed = new Set(['sent', 'failed', 'uncertain', 'blocked']);
    if (!allowed.has(status)) throw new Error('invalid outbox status');
    const now = Date.now();
    db.prepare('UPDATE outbox SET status=?,attempts=attempts+1,receipt=?,error=?,updated_at=? WHERE id=?')
      .run(status, clean(receipt, 4000), clean(error, 2000), now, String(id));
    return { id, status };
  }

  function listOutbox({ status = '', limit = 50 } = {}) {
    return status
      ? db.prepare('SELECT * FROM outbox WHERE status=? ORDER BY created_at DESC LIMIT ?').all(status, clamp(limit, 1, 200))
      : db.prepare('SELECT * FROM outbox ORDER BY created_at DESC LIMIT ?').all(clamp(limit, 1, 200));
  }

  function stats() {
    return {
      contacts: db.prepare('SELECT count(*) AS n FROM contacts').get().n,
      traits: db.prepare("SELECT count(*) AS n FROM contact_traits WHERE status='active'").get().n,
      events: db.prepare('SELECT count(*) AS n FROM contact_events').get().n,
      affinityEvents: db.prepare('SELECT count(*) AS n FROM affinity_events').get().n,
      comments: db.prepare('SELECT count(*) AS n FROM sns_comments').get().n,
      unresolvedComments: db.prepare("SELECT count(*) AS n FROM sns_comments WHERE status='new'").get().n,
      outbox: db.prepare('SELECT count(*) AS n FROM outbox').get().n,
      outboxUncertain: db.prepare("SELECT count(*) AS n FROM outbox WHERE status='uncertain'").get().n,
    };
  }

  function health() {
    const integrity = db.prepare('PRAGMA integrity_check').get();
    return {
      integrity: integrity?.integrity_check ?? 'unknown',
      ...stats(),
      owner: getContact(contactKeyForNumeric(ownerId)),
      orphanTraits: db.prepare('SELECT count(*) AS n FROM contact_traits WHERE contact_key NOT IN (SELECT key FROM contacts)').get().n,
      duplicateComments: db.prepare('SELECT count(*) AS n FROM (SELECT post_id,comment_id,count(*) c FROM sns_comments GROUP BY post_id,comment_id HAVING c>1)').get().n,
    };
  }

  ensureSchema();
  seedContacts();
  return {
    ensureSchema, seedContacts, getContact, upsertContact, addTrait, recordEvent,
    adjustAffinity, setImpression, applyContactExtraction, recordComment, listComments, listContacts, draftCommentReply,
    beginOutbox, finishOutbox, listOutbox,
    contextBlock, stats, health,
    ownerKey: contactKeyForNumeric(ownerId), ownerId, ownerName,
  };
}
