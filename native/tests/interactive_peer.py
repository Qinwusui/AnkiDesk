#!/usr/bin/python3
"""Agent IPC fixture, copied beside a private lab executable, never packaged."""
import json
import select
import sys
from pathlib import Path

folder = Path(__file__).resolve().parent
if not (folder/'fixture-only').is_file():
    raise SystemExit(64)
accepted = False
while True:
    if select.select([sys.stdin], [], [], .04)[0]:
        raw = sys.stdin.buffer.readline()
        if not raw:
            break
        frame = json.loads(raw)
        assert set(frame) <= {'v', 'op', 'origin', 'lab', 'interactive', 'serial', 'devices', 'status', 'focus',
                              'truncated', 'deviceNotice', 'revoke', 'accountIssue', 'accountSequence',
                              'verificationEmail', 'retrySeconds', 'canUpgrade', 'review', 'adopted'}
        assert frame['lab'] and frame['interactive'] and frame['origin'].startswith('https://127.0.0.1:')
        count = len(frame['devices'])
        for device in frame['devices']:
            required = {'local', 'name', 'online', 'platform', 'id'}
            assert required <= set(device) <= required | {'lastSeen'}
        if 'review' in frame:
            assert frame['status'] == 'review-upgrade' and set(frame['review']) == {'device', 'nonce'}
        if 'revoke' in frame:
            assert set(frame['revoke']) == {'peer', 'nonce'}
        print(json.dumps({'v': 1, 'op': 'frame', 'serial': frame['serial'], 'count': count}), flush=True)
        tmp = folder/'current.tmp'
        tmp.write_text(json.dumps(frame))
        tmp.replace(folder/'current')
        with (folder/'observations').open('a') as f:
            print(frame['status'], count, file=f)
        accepted = frame['status'] in ('login', 'verify', 'denied', 'unavailable', 'online', 'review-upgrade')
    if accepted and (folder/'request').exists():
        message = (folder/'request').read_bytes()
        (folder/'request').unlink()
        sys.stdout.buffer.write(message+b'\n')
        sys.stdout.buffer.flush()
