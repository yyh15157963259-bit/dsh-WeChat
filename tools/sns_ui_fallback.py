"""Durable handoff to DSH's existing observed-desktop publisher. No UI input here."""
import json
import time
from pathlib import Path
import sns_native_client as native

SAFE_FAILURES = {'prepare_failed', 'prepare_failed_unknown', 'prepare_queue_failed_unknown',
                 'failed_before_native', 'journal_failed_no_dispatch'}


def definite_failure(state):
    remote = state.get('lastRemote') or {}
    if (state.get('transportFailedBeforeSubmit') is True and not state.get('submitAttempted')
            and state.get('phase') in {'prepare_reserved', 'prepared'}):
        return True  # Only preparation/GET failed; no native submit POST was ever started.
    # A false acceptance flag, empty cache, HTTP error or timeout is not a rejection.
    # Recovered journals may precede a dispatched call; never infer from those.
    return (remote.get('requestId') == state['payload']['requestId']
            and remote.get('payloadHash') == state['payloadHash']
            and remote.get('status') in SAFE_FAILURES
            and remote.get('nativeSendInvoked', remote.get('nativeAttempted')) is False
            and not remote.get('recovered'))


class UIFallback:
    def __init__(self, gate):
        self.gate = gate
        gate.db.execute('''CREATE TABLE IF NOT EXISTS ui_fallback (
            request_id TEXT PRIMARY KEY, payload_json TEXT NOT NULL, state_path TEXT NOT NULL,
            reason TEXT NOT NULL, queued_at REAL NOT NULL, phase TEXT NOT NULL,
            click_reserved_at REAL, baseline_json TEXT, receipt_json TEXT, proof_json TEXT)''')
        if 'proof_json' not in {row[1] for row in gate.db.execute('PRAGMA table_info(ui_fallback)')}:
            gate.db.execute('ALTER TABLE ui_fallback ADD COLUMN proof_json TEXT')

    def queue(self, state, state_path):
        if not definite_failure(state):
            raise ValueError('No explicit native failure before sending; check the same request')
        payload = state['payload']
        native.validate_payload(payload)
        if payload['audience'] != 'public' or native.payload_hash(payload) != state['payloadHash']:
            raise ValueError('Fallback content/account/audience integrity failed')
        attempt = self.gate.attempt(payload['requestId'])
        if not attempt or attempt['payload_hash'] != state['payloadHash']:
            raise ValueError('Fallback must share the original saved cooldown reservation')
        if Path(attempt['state_path']).resolve() != Path(state_path).resolve():
            raise ValueError('Original state path mismatch')
        proof = {key: state.get(key) for key in
                 ('lastRemote', 'phase', 'submitAttempted', 'transportFailedBeforeSubmit', 'lastError')}
        self.gate.db.execute('INSERT OR IGNORE INTO ui_fallback VALUES (?,?,?,?,?,?,NULL,NULL,NULL,?)',
                             (payload['requestId'], json.dumps(payload, ensure_ascii=False),
                              str(Path(state_path).resolve()),
                              (state.get('lastRemote') or {}).get('status', 'transport_failed_before_submit'),
                              time.time(), 'ui_ready', json.dumps(proof)))
        item = self.get(payload['requestId'])
        if item['phase'] == 'ui_ready':
            self.gate.finish(payload['requestId'], 'native_failed; ui_fallback_ready')
        return item

    def get(self, request_id):
        row = self.gate.db.execute('SELECT * FROM ui_fallback WHERE request_id=?', (request_id,)).fetchone()
        if not row:
            raise ValueError('No queued UI fallback for this request')
        item = dict(row)
        item['payload'] = json.loads(item.pop('payload_json'))
        saved = native.load(item['state_path'])
        item['native_failure_proof'] = json.loads(item.pop('proof_json') or '{}')
        # The proof was captured before handoff. GET after WeChat restarts may
        # return journal_only_check_required; it cannot erase this route decision.
        if saved['payload'] != item['payload'] or not definite_failure({**saved, **item['native_failure_proof']}):
            raise ValueError('Fallback content changed or its original failure proof is missing')
        item['baseline'] = json.loads(item.pop('baseline_json') or '[]')
        item['receipt'] = json.loads(item.pop('receipt_json') or 'null')
        return item

    def reserve_click(self, request_id, posts):
        item = self.get(request_id)
        if item['phase'] != 'ui_ready':
            raise ValueError('UI click already reserved or completed; verify only, never click again')
        # Baseline must be captured successfully before the single Publish click.
        baseline = json.dumps([str(p['serverId']) for p in posts])
        cur = self.gate.db.execute('''UPDATE ui_fallback SET phase='ui_click_reserved',
            click_reserved_at=?, baseline_json=? WHERE request_id=? AND phase='ui_ready' ''',
                                  (time.time(), baseline, request_id))
        if cur.rowcount != 1:
            raise ValueError('Another UI publisher already claimed this request')
        self.gate.finish(request_id, 'ui_click_reserved; verify_only_after_interruption')
        return self.get(request_id)

    def verify(self, request_id, posts):
        item = self.get(request_id)
        if item['phase'] == 'ui_receipt_observed':
            return item
        if item['phase'] != 'ui_click_reserved':
            raise ValueError('No UI click reservation to verify')
        candidates = [p for p in posts if str(p['serverId']) not in item['baseline']
                      and str(p['serverId']).isdigit() and int(p['serverId']) > 0
                      and p['account'] == item['payload']['expectedAccount']
                      and p['text'] == item['payload']['text'] and p['private'] == 0
                      and p['style'] == 2
                      and item['click_reserved_at'] - 2 <= p['created'] <= item['click_reserved_at'] + 600]
        if len(candidates) == 1:
            receipt = {'publicationObserved': True, 'serverId': str(candidates[0]['serverId']),
                       'account': candidates[0]['account'], 'audience': 'public',
                       'attribution': 'content_and_time_only; UI has no linked native clientId'}
            self.gate.db.execute("UPDATE ui_fallback SET phase='ui_receipt_observed', receipt_json=? WHERE request_id=?",
                                 (json.dumps(receipt), request_id))
            self.gate.finish(request_id, 'ui_publication_observed')
        return self.get(request_id)


def handoff(item):
    if item['phase'] != 'ui_ready':
        return {'route': 'ui_fallback', 'phase': item['phase'], 'requestId': item['request_id'],
                'published': item['phase'] == 'ui_receipt_observed', 'retry_sns': False,
                'instruction': 'Publish click already reserved or completed. Use --ui-check only; never click again.'}
    return {'success': False, 'route': 'ui_fallback', 'phase': item['phase'],
            'requestId': item['request_id'], 'state': item['state_path'], 'payload': item['payload'],
            'nativeError': item['reason'], 'retry_sns': False, 'published': False,
            'errorDetail': (item['native_failure_proof'].get('lastRemote') or {}).get('error')
                           or item['native_failure_proof'].get('lastError'),
            'instruction': ('Use the locally configured observed-mouse workflow for WeChat Moments. '
                            'Verify the robot account, exact text and public audience. '
                            'Before clicking Publish run sns-publish.py --ui-begin ' + item['request_id'] +
                            '. Click only when it returns ui_click_reserved, once. '
                            'Then use --ui-check with the same ID. Never create a new SNS request.')}
