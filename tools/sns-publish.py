#!/usr/bin/env python3
"""Public SNS publisher: saved dice cooldown, no automatic retries or test posts."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid

from sns_publish_policy import Cooldown, VERSION, load_policy
import sns_native_client as native
from sns_ui_fallback import UIFallback, definite_failure, handoff

CLIENT = str(Path(__file__).with_name('sns_native_client.py'))
ROOT = Path(os.environ.get('WECHATAGENT_ROOT', Path.cwd())).resolve()
TOKEN_FILE = Path(os.environ.get('WECHAT_HOOK_TOKEN_FILE', ROOT / 'state' / 'hook' / 'native-token.txt'))
BASE = 'http://127.0.0.1:30001'
STATE_DIR = Path(os.environ.get('BIGFISH_SNS_STATE', ROOT / 'state' / 'sns-posts'))


def read_posts():
    reader = native.open_cache(os.environ.get('BIGFISH_TOOL_DIR', Path(__file__).parent))
    try:
        return native.cache_posts(reader)
    finally:
        reader.close()


def queue_fallback(gate, state_path, saved, content=None):
    if content is not None and saved['payload']['text'] != content:
        raise ValueError('Prepared text changed; stop without any fallback')
    if not definite_failure(saved):
        return None
    request_id = saved['payload']['requestId']
    if not gate.attempt(request_id):
        gate.reserve(request_id, saved['payloadHash'], state_path)
    item = UIFallback(gate).queue(saved, state_path)
    print(json.dumps(handoff(item), ensure_ascii=False, indent=2))
    return 3


def run(args):
    token = TOKEN_FILE.read_text(encoding='utf-8-sig').strip()
    env = dict(os.environ, WECHAT_AGENT_TOKEN=token, PYTHONIOENCODING='utf-8')
    result = subprocess.run([sys.executable, CLIENT] + args, capture_output=True,
                            text=True, encoding='utf-8', env=env, timeout=120)
    output = (result.stdout or result.stderr or '').strip()
    if output:
        print(output)
    return result.returncode, output


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    text = parser.add_mutually_exclusive_group()
    text.add_argument('--text')
    text.add_argument('--text-file', type=Path)
    parser.add_argument('--state', type=Path)
    parser.add_argument('--prepare-only', action='store_true', help='Native object preparation, never submit')
    parser.add_argument('--dry-run', action='store_true', help='Local validation only: no token or HTTP access')
    parser.add_argument('--status', action='store_true', help='Read local cooldown only')
    parser.add_argument('--check-state', type=Path, help='Check the existing request, never prepare or submit')
    ui = parser.add_mutually_exclusive_group()
    ui.add_argument('--ui-job', help='Read an existing UI fallback; never clicks')
    ui.add_argument('--ui-begin', help='Reserve the single desktop Publish click before clicking')
    ui.add_argument('--ui-check', help='Verify existing UI fallback from the read-only cache')
    args = parser.parse_args(argv)
    gate = None
    reservation = None
    try:
        policy = load_policy()
        gate = Cooldown()
        if args.ui_job or args.ui_begin or args.ui_check:
            fallback = UIFallback(gate)
            request_id = args.ui_job or args.ui_begin or args.ui_check
            if args.ui_begin:
                item = fallback.reserve_click(request_id, read_posts())
            elif args.ui_check:
                item = fallback.verify(request_id, read_posts())
            else:
                item = fallback.get(request_id)
            print(json.dumps(item, ensure_ascii=False, indent=2))
            return 0 if item['phase'] in {'ui_click_reserved','ui_receipt_observed'} else 3
        if args.check_state:
            result, _ = run(['--check', '--state', str(args.check_state)])
            if result != 0 and args.check_state.exists():
                saved = native.load(args.check_state)
                # Legacy requests outside this publisher never gain a new quota reservation.
                if gate.attempt(saved['payload']['requestId']):
                    routed = queue_fallback(gate, args.check_state, saved)
                    if routed is not None:
                        return routed
            return result
        if args.status:
            print(json.dumps({'version': VERSION, 'audience': policy['audience'],
                              'cooldown': gate.status(), 'automatically_posts': False}, ensure_ascii=False, indent=2))
            return 0
        content = args.text_file.read_text(encoding='utf-8-sig') if args.text_file else args.text
        payload = {'requestId': uuid.uuid4().hex, 'expectedAccount': native.ROBOT,
                   'text': content, 'audience': 'public'}
        native.validate_payload(payload)
        gate.require_ready()  # No native preparation while the cooldown is active.
        if args.dry_run:
            print(json.dumps({'version': VERSION, 'audience': 'public', 'text_bytes': len(content.encode('utf-8')),
                              'native_requests': 0, 'submit_attempts': 0, 'dice_reserved': False}, ensure_ascii=False, indent=2))
            return 0
        STATE_DIR.mkdir(parents=True, exist_ok=True)
        state_path = args.state or STATE_DIR / (time.strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:8] + '.json')
        if state_path.exists():
            raise ValueError('State file exists; use --check-state rather than preparing another request')
        result, _ = run(['--prepare', '--state', str(state_path), '--base-url', BASE,
                         '--audience', 'public', '--text', content])
        if args.prepare_only:
            return result
        if result != 0:
            if state_path.exists():
                routed = queue_fallback(gate, state_path, native.load(state_path), content)
                if routed is not None:
                    return routed
            return result
        saved = native.load(state_path)
        if saved['payload']['audience'] != 'public' or saved['payload']['text'] != content or saved['phase'] != 'prepared' or saved.get('submitAttempted'):
            raise ValueError('Saved state is not a fresh prepared public request; do not submit')
        if not saved.get('previewChecks') or not all(saved['previewChecks'].values()):
            raise ValueError('Native preview did not pass; do not submit')
        reservation = saved['payload']['requestId']
        timing = gate.reserve(reservation, saved['payloadHash'], state_path)
        print(json.dumps({'dice_cooldown': timing}, ensure_ascii=False))
        # Reserve durably before the child process can send even one POST.
        result, _ = run(['--submit', '--state', str(state_path)])
        gate.finish(reservation, 'receipt_confirmed' if result == 0 else 'uncertain_or_failed; check_same_state')
        if result != 0:
            # Refresh the same GET/cache state, never repeat POST. A timeout alone
            # does not route to a second publisher.
            check_result, _ = run(['--check', '--state', str(state_path)])
            if check_result == 0:
                gate.finish(reservation, 'receipt_confirmed')
                return 0
            routed = queue_fallback(gate, state_path, native.load(state_path), content)
            if routed is not None:
                return routed
        return result
    except Exception as error:
        if gate is not None and reservation is not None:
            gate.finish(reservation, 'uncertain_or_failed; check_same_state')
        print(json.dumps({'success': False, 'error': str(error), 'no_automatic_retry': True}, ensure_ascii=False))
        return 1
    finally:
        if gate is not None:
            gate.close()


if __name__ == '__main__':
    raise SystemExit(main())
