"""Isolated authenticated remote view. Requires the synthetic-only worker build."""
import datetime as dt
import json
import os
import re
import signal
import time
from lab import Lab, WORK, BIN
from signed_file import Peer
from transfer_check import sha
from ui_check import children


def view(p):
    return p.frame().get('desktop') or {}


def phase(p, expected, prior=None, timeout=22):
    def check():
        state = view(p)
        if state.get('sid') == prior:
            return None
        if state.get('phase') == expected:
            return state
        if state.get('phase') in ('failed', 'timeout', 'interrupted', 'ended', 'declined'):
            raise RuntimeError('unexpected view status: '+state['phase'])
    return p.wait(check, 'missing '+expected, timeout)


def invite(a, b, relay=False, probe=False, tls=False):
    previous = view(b).get('sid')
    a.send('view', peer=b.id, relay=relay, inputProbe=probe, forceTls=tls)
    pending = phase(b, 'prompt', previous)
    assert pending['host'] and pending['peer'] == a.id
    # Independent IPC snapshots may arrive in either order after a restart.
    # Never interpret the previous route's terminal phase as the new result.
    a.wait(lambda: view(a).get('sid') == pending['sid'], 'controller did not publish the current request')
    assert len(children(a.agent.pid)) == len(children(b.agent.pid)) == 1
    return dict(sid=pending['sid'], peer=a.id)


def establish(a, b, relay, probe=False, tls=False):
    start = len(a.events())
    other = len(b.events())
    key = invite(a, b, relay, probe, tls)
    b.send('allow-control' if probe else 'allow-view', inputProbe=probe, forceTls=tls, **key)
    b.wait(lambda: 'view-active' in b.events()[other:], 'no media source')
    av = phase(a, 'active')
    bv = phase(b, 'active')
    assert av['sid'] == bv['sid'] == key['sid'] and av['relay'] == bv['relay'] == relay
    assert av.get('control') == bv.get('control') == probe
    for p, i in ((a, start), (b, other)):
        events = p.events()[i:]
        assert events.index('view-verified') < events.index('view-active')
        assert len(children(p.agent.pid)) == 2
    a.wait(lambda: 'view-decoded ' in a.events()[start:], 'no decoded frame changes')
    if probe:
        b.wait(lambda: 'view-input-fixture' in b.events()[other:], 'no validated fixture input', 10)
    else:
        assert 'view-input-fixture' not in b.events()[other:]
    return key, start


def decoded(a, start):
    values = re.findall(r'^view-decoded (\d+)$', a.events()[start:], re.M)
    return int(values[-1]) if values else 0


def clipboard(a, b):
    def clip(p): return view(p).get('clipboard') or {}
    for p in [a, b]:
        p.wait(lambda: clip(p).get('ready'), 'missing exchange channel')

    def command(p, op, offer=0):
        s = view(p)
        p.send('clipboard-'+op, sid=s['sid'], peer=s['peer'], id=offer)
    command(a, 'send')
    offer = b.wait(lambda: clip(b).get('id'), 'no clipboard offer')
    command(b, 'accept', offer+1)
    time.sleep(.7)
    assert clip(b)['id'] == offer
    command(b, 'decline', offer)
    a.wait(lambda: clip(a).get('result') == 'declined', 'no refusal')
    b.wait(lambda: not clip(b).get('id'), 'receiver did not clear declined proposal')
    for sender, receiver in [(a, b), (b, a)]:
        command(sender, 'send')
        proposal = receiver.wait(lambda: clip(receiver).get('id'), 'no clipboard offer')
        print('Validating clipboard proposal', proposal, clip(receiver))
        command(receiver, 'accept', proposal)
        receiver.wait(lambda: clip(receiver).get('result') == 'received', 'clipboard verification failed')
        sender.wait(lambda: clip(sender).get('result') == 'delivered', 'no clipboard receipt')
        assert view(sender)['phase'] == view(receiver)['phase'] == 'active'
    print('PASS stale clipboard decision, refusal, two-way accepted Unicode fixture, video continued')


def exercise(a, b):
    denied = invite(a, b)
    b.send('allow-control', sid='00000000-0000-4000-8000-000000000000', peer=a.id)
    time.sleep(.8)
    assert view(b)['phase'] == 'prompt' and 'host-worker' not in b.events()
    b.send('deny-view', **denied)
    phase(b, 'declined')
    phase(a, 'ended')
    assert 'viewer-worker' not in a.events() and 'host-worker' not in b.events()
    print('PASS stale decision ignored; rejected request starts no media workers')
    time.sleep(1.1)
    results = []
    for relay in (False, True):
        key, start = establish(a, b, relay, probe=True)
        clipboard(a, b)
        (a.profile/'close-ui').touch()
        a.wait(lambda: len(children(a.agent.pid)) == 1, 'UI close failed')
        before = decoded(a, start)
        a.wait(lambda: decoded(a, start) >= before+60, 'video stopped when UI closed', 10)
        frames = decoded(a, start)
        b.send('end-view', **key)
        phase(b, 'ended')
        a.wait(lambda: not children(a.agent.pid), 'viewer did not exit')
        b.wait(lambda: len(children(b.agent.pid)) == 1, 'host did not exit')
        (a.profile/'open-ui').touch()
        a.ready(b)
        phase(a, 'ended')
        print('PASS', 'TURN/UDP' if relay else 'direct', 'CPace → renegotiation → Metal; changing frames', frames)
        results.append({'relay': relay, 'changing_frames_at_least': frames,
                       'two_way_clipboard_fixture': True, 'synthetic_input_verified_no_os': True, 'continued_after_ui_close': True, 'workers_reaped': True})
        time.sleep(1.1)
    return results


def negative():
    with Lab(tamper=True) as lab:
        a = Peer(lab, 'a', desktop=True)
        b = Peer(lab, 'b', desktop=True)
        a.ready(b)
        b.ready(a)
        key = invite(a, b)
        b.send('allow-view', **key)
        a.wait(lambda: 'viewer-worker' in a.events(), 'viewer did not initiate signed offer')
        for p in (a, b):
            p.wait(lambda: view(p).get('phase') in ('ended', 'failed',
                   'timeout'), 'tampered fingerprint not rejected', 35)
            assert 'view-active' not in p.events() and 'view-verified' not in p.events()
            assert len(children(p.agent.pid)) == 1
        a.shutdown()
        b.shutdown()
        assert 'host-worker' not in b.events() and not b.frame().get('trusted')
        print('PASS changed DTLS fingerprint: zero authorization, no Host spawned, Viewer reaped')


def concurrency(lab, a, b):
    c = Peer(lab, 'c', desktop=True)
    c.ready(b)
    b.ready(c)
    a.ready(b)
    key, start = establish(a, b, False)
    # Occupied target rejects a third client; being viewed cannot initiate another view.
    c.send('view', peer=b.id)
    phase(c, 'ended')
    b.send('view', peer=c.id)
    time.sleep(.8)
    assert 'viewer-worker' not in b.events() and 'host-worker' not in c.events()
    assert view(b)['sid'] == key['sid'] and view(b)['phase'] == 'active'
    assert len(children(c.agent.pid)) == 1
    # Transfer runs during the active session. Kill only the authenticated Viewer.
    sample = a.root/'while-viewing.bin'
    sample.write_bytes(os.urandom(5*1024*1024+7))
    dest = b.root/'parallel'
    dest.mkdir()
    a.send('send-file', peer=b.id, path=str(sample), rate=1048576)
    offer = b.phase('offer', None)
    b.send('accept-file', directory=str(dest), job=offer['job'], sid=offer['sid'])
    b.phase('receiving', None)
    assert len(children(a.agent.pid)) == len(children(b.agent.pid)) == 3
    frameCount = decoded(a, start)
    a.wait(lambda: decoded(a, start) > frameCount, 'video frozen during transfer')
    viewer = int(re.search(r'^viewer-worker (\d+)$', a.events()[start:], re.M)[1])
    assert viewer in children(a.agent.pid)
    os.kill(viewer, signal.SIGKILL)
    a.wait(lambda: view(a).get('phase') == 'failed', 'worker exit not detected')
    b.wait(lambda: view(b).get('phase') in ('failed', 'ended'), 'host not stopped')
    a.phase('complete', None)
    b.phase('complete', None)
    assert sha(sample) == sha(dest/sample.name) and all(d['online'] for d in lab.devices())
    a.ready(b)
    b.ready(a)
    c.shutdown()
    print('PASS occupied host and nested view denied; killing Viewer did not interrupt independent transfer')
    # A revoked endpoint must stop its worker and lose its active lease.
    time.sleep(1.1)
    key, start = establish(a, b, False)
    media = int(re.findall(r'^host-worker (\d+)$', b.events(), re.M)[-1])
    assert media in children(b.agent.pid)
    lab.call('/v1/devices/'+b.id, token=lab.observer['access_token'], method='DELETE')
    assert b.agent.wait(12) == 3
    a.wait(lambda: view(a).get('phase') in ('ended', 'failed'), 'viewer not stopped on revocation')
    try:
        os.kill(media, 0)
    except ProcessLookupError:
        pass
    else:
        raise RuntimeError('host worker survived revocation')
    assert len(children(a.agent.pid)) == 1 and len(lab.devices()) == 2
    a.shutdown()
    print('PASS active host revocation: no orphaned worker, no re-registration')


def main():
    os.umask(0o077)
    path = WORK/'runs'/dt.datetime.now().strftime('mac-view-%Y%m%d-%H%M%S')
    path.mkdir()
    print(path)
    report = {'complete': False, 'scope': 'two signed Agents, separate macOS viewer and pattern-only host, scripted local consent, no screen capture or OS input',
              'sha256': {n: sha(BIN/n) for n in ('AnkiDeskAgent', 'AnkiDeskViewer', 'AnkiDeskHost', 'ankideskd')}}
    with Lab(relay=True) as lab:
        a = Peer(lab, 'a', desktop=True)
        b = Peer(lab, 'b', desktop=True)
        try:
            a.ready(b)
            b.ready(a)
            report['results'] = exercise(a, b)
            concurrency(lab, a, b)
        except Exception:
            for p in (a, b):
                print(p.root.name, 'trace:', [line for line in p.events().splitlines() if line.startswith(
                    ('viewer-', 'view-', 'host-', 'desktop ', 'ui-', 'pong', 'retrying'))][-19:])
                if (p.root/'frame').exists():
                    print('phase:', view(p).get('phase'), view(p).get('clipboard'))
            raise
    negative()
    report['negative_checks'] = ['stale-decision', 'explicit-denial', 'occupied-host',
                                 'no-nested-view', 'viewer-crash-transfer-continues', 'host-revoked', 'dtls-mismatch']
    report['complete'] = True
    (path/'report.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
