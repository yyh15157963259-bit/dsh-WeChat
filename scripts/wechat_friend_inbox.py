"""Read actual incoming friend requests from the selected account, query-only."""
import hashlib
import pathlib
import re
import threading
import time


def request_id(account, username, ticket, scene, timestamp):
    import json
    value = [account, username, ticket, int(scene), int(timestamp)]
    return hashlib.sha256(json.dumps(value, separators=(',', ':'), ensure_ascii=False).encode()).hexdigest()


def normal_friend(row):
    # A stranger/contact cache entry alone does not prove friendship.
    return bool(row and int(row[0]) == 1 and (int(row[1]) & 1) and int(row[2]) == 0)


class FriendInbox:
    def __init__(self, nt, account_path, account, passphrase):
        self.nt, self.path, self.account, self.passphrase = nt, pathlib.Path(account_path), account, passphrase
        self.keys, self.lock = {}, threading.Lock()

    def connect(self, relative):
        file = self.path / 'db_storage' / relative
        with file.open('rb') as stream:
            salt = stream.read(16)
        with self.lock:
            cache = self.keys.get(str(file))
            if not cache or cache[0] != salt:
                if self.nt.verify_passphrase_native(self.passphrase, str(file)) is not True:
                    raise RuntimeError('FRIEND_DATABASE_CREDENTIAL_UNVERIFIED')
                key = hashlib.pbkdf2_hmac('sha512', bytes.fromhex(self.passphrase), salt, 256000, 32).hex()
                cache = (salt, key + salt.hex())
                self.keys[str(file)] = cache
        conn = self.nt.require_sqlcipher().connect(file.resolve().as_uri() + '?mode=ro', uri=True)
        try:
            conn.execute('PRAGMA key = "x\'' + cache[1] + '\'"')
            conn.execute('PRAGMA query_only=ON')
            conn.execute('PRAGMA busy_timeout=3000')
            conn.execute('SELECT count(*) FROM sqlite_master').fetchone()
            return conn
        except Exception:
            conn.close()
            raise RuntimeError('FRIEND_DATABASE_READ_UNAVAILABLE') from None

    def rows(self, since):
        conn = self.connect('general/general.db')
        try:
            # Binary detail_buf is deliberately excluded; never decode as UTF-8.
            return conn.execute('SELECT user_name_, encrypt_user_name_, ticket_, scene_, timestamp_ FROM FMessageTable '
                'WHERE type_=37 AND is_sender_=0 AND timestamp_>=? '
                'ORDER BY timestamp_ DESC, rowid DESC LIMIT 512', (since,)).fetchall()
        finally:
            conn.close()

    def scan(self, since, lookup=None):
        now, latest, result = int(time.time()), set(), []
        conn = self.connect('contact/contact.db')
        try:
            for username, verify_username, ticket, scene, timestamp in self.rows(since):
                if not isinstance(username, str) or not username or username in latest:
                    continue
                latest.add(username)
                if ('@' in username or username == self.account or not isinstance(ticket, str)
                        or not isinstance(verify_username, str) or not verify_username.startswith('v3_')
                        or not 16 <= len(verify_username) <= 256
                        or not re.fullmatch(r'v3_[A-Za-z0-9_-]+(?:@stranger)?', verify_username)
                        or not 16 <= len(ticket) <= 4096 or not ticket.startswith('v4_') or not isinstance(scene, int)
                        or not 0 <= scene <= 65535 or not isinstance(timestamp, int)
                        or not since <= timestamp <= now + 300):
                    continue
                identity = request_id(self.account, username, ticket, scene, timestamp)
                if lookup and identity != lookup:
                    continue
                contact = conn.execute('SELECT local_type, flag, delete_flag FROM contact WHERE username=?', (username,)).fetchone()
                friend = normal_friend(contact)
                if lookup:
                    return {'requestId': identity, 'account': self.account, 'currentFriend': friend,
                        'contactState': list(contact) if contact else None}
                if not friend:
                    result.append({'requestId': identity, 'account': self.account, 'username': username, 'verifyUsername': verify_username,
                        'ticket': ticket, 'scene': scene, 'timestamp': timestamp})
            if lookup:
                raise LookupError('FRIEND_REQUEST_NO_LONGER_CURRENT')
            return result
        finally:
            conn.close()
