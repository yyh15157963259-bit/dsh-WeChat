"""Durable local SNS cooldown. No network, WeChat access, or scheduled sends."""
import json
import os
import secrets
import sqlite3
import time
from datetime import datetime, timezone, timedelta
from pathlib import Path

VERSION = '2026.10.28.4'
STATE_ROOT = Path(os.environ.get('BIGFISH_STATE_DIR', Path.cwd() / 'state'))
DEFAULT_POLICY = STATE_ROOT / 'sns-publication-policy.json'
DEFAULT_DB = STATE_ROOT / 'sns-publication-cooldown.sqlite'


def local_time(value):
    return datetime.fromtimestamp(value, timezone(timedelta(hours=8))).isoformat(timespec='seconds')


def load_policy(file=DEFAULT_POLICY):
    value = json.loads(Path(file).read_text(encoding='utf-8-sig'))
    expected = {'audience': 'public', 'dice_sides': 6, 'hours_per_point': 2,
                'minute_jitter_max': 119, 'second_jitter_max': 59,
                'minimum_interval_seconds': 7200, 'automatic_retry': False}
    if any(type(value.get(key)) is not type(wanted) or value[key] != wanted for key, wanted in expected.items()):
        raise ValueError('SNS publication policy does not match the reviewed public/dice policy')
    return value


class Cooldown:
    def __init__(self, file=DEFAULT_DB, randbelow=secrets.randbelow):
        self.file = Path(file)
        self.file.parent.mkdir(parents=True, exist_ok=True)
        self.randbelow = randbelow
        self.db = sqlite3.connect(self.file, timeout=5, isolation_level=None)
        self.db.row_factory = sqlite3.Row
        self.db.execute('PRAGMA journal_mode=WAL')
        self.db.execute('PRAGMA synchronous=FULL')
        self.db.execute('''CREATE TABLE IF NOT EXISTS attempts (
            request_id TEXT PRIMARY KEY, payload_hash TEXT NOT NULL, state_path TEXT NOT NULL,
            reserved_at REAL NOT NULL, face INTEGER NOT NULL, minutes INTEGER NOT NULL,
            seconds INTEGER NOT NULL, delay_seconds INTEGER NOT NULL, next_allowed_at REAL NOT NULL,
            outcome TEXT NOT NULL)''')

    def status(self, now=None):
        now = time.time() if now is None else now
        row = self.db.execute('SELECT * FROM attempts ORDER BY next_allowed_at DESC LIMIT 1').fetchone()
        if row is None:
            return {'ready': True, 'last_dice': None, 'next_allowed_at': None}
        return {'ready': now >= row['next_allowed_at'], 'last_request_id': row['request_id'],
                'last_dice': {'face': row['face'], 'minutes': row['minutes'], 'seconds': row['seconds']},
                'delay_seconds': row['delay_seconds'], 'next_allowed_at': row['next_allowed_at'],
                'next_allowed_local': local_time(row['next_allowed_at']),
                'remaining_seconds': max(0, int(row['next_allowed_at'] - now + .999)),
                'outcome': row['outcome']}

    def require_ready(self, now=None):
        status = self.status(now)
        if not status['ready']:
            raise ValueError('SNS cooldown active until ' + status['next_allowed_local'] + '; do not prepare or submit')
        return status

    def reserve(self, request_id, payload_hash, state_path, now=None):
        now = time.time() if now is None else now
        self.db.execute('BEGIN IMMEDIATE')
        try:
            if self.db.execute('SELECT 1 FROM attempts WHERE request_id=?', (request_id,)).fetchone():
                raise ValueError('This request already reserved a submit attempt; check its saved state without resending')
            self.require_ready(now)
            face, minutes, seconds = self.randbelow(6) + 1, self.randbelow(120), self.randbelow(60)
            delay = face * 7200 + minutes * 60 + seconds
            self.db.execute('INSERT INTO attempts VALUES (?,?,?,?,?,?,?,?,?,?)',
                            (request_id, payload_hash, str(state_path), now, face, minutes, seconds,
                             delay, now + delay, 'reserved_before_submit'))
            self.db.execute('COMMIT')
            return self.status(now)
        except BaseException:
            self.db.execute('ROLLBACK')
            raise

    def finish(self, request_id, outcome):
        # Uncertainty and failures retain exactly the same cooldown and dice draw.
        self.db.execute('UPDATE attempts SET outcome=? WHERE request_id=?', (outcome, request_id))

    def attempt(self, request_id):
        row = self.db.execute('SELECT * FROM attempts WHERE request_id=?', (request_id,)).fetchone()
        return dict(row) if row else None

    def close(self):
        self.db.close()
