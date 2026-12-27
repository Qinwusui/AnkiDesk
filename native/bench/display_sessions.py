"""Real Agent/Host/Viewer route, lab binaries only. Never uses a desktop capture or an OS input sink."""
import datetime as dt
import json
import os
import re
import time
from desktop_check import view, phase, clipboard
from signed_file import Peer
from lab import WORK, BIN, Lab
from ui_check import children
from transfer_check import sha
from view_cycles import record


def counts(peer, start, mask, serial):
    seen = re.findall(r'^display-sample (\d+) (\d+) (\[[0-9,]+\])$', peer.events()[start:], re.M)
    if not seen or (int(seen[-1][0]), int(seen[-1][1])) != (mask, serial):
        return None
    return json.loads(seen[-1][2])


def exercise(viewer, host, count, control, relay, requester):
    a, b = viewer, host
    start, other = len(a.events()), len(b.events())
    prior = view(b).get('sid')
    a.send('view', owner=a.id, peer=b.id, displays=count, inputProbe=control, relay=relay)
    pending = phase(b, 'prompt', prior)
    sid = pending['sid']
    a.wait(lambda: view(a).get('sid') == sid, 'missing session')
    assert pending['peer'] == a.id and len(children(b.agent.pid)) == 1
    b.send('allow-control' if control else 'allow-view', peer=a.id, sid=sid, inputProbe=control, relay=relay)
    for peer, offset in [(a, start), (b, other)]:
        peer.wait(lambda: 'view-active' in peer.events()[offset:] or view(peer).get('phase') == 'failed', 'no media')
        status = phase(peer, 'active')
        assert status['control'] == control and status['displayCount'] == count and status['sid'] == sid and status['relay'] == relay
        assert peer.events()[offset:].index('view-verified') < peer.events()[offset:].index('view-active')
    if control:
        b.wait(lambda: 'view-input-fixture' in b.events()[other:], 'fixed authorized input was not accepted', 10)
    else:
        assert 'view-input-fixture' not in b.events()[other:]
    ids = [set(children(p.agent.pid)) for p in (a, b)]
    assert all(len(p) == 2 for p in ids)
    assert a.frame()['resources']['count'] == 1 and a.frame()['resources']['reserved'] >= 40+150*count
    samples = []
    all_screens = (1 << count)-1
    for serial, command in enumerate([1, all_screens, 256, all_screens, 2, 1, all_screens, 512]):
        mask = all_screens if command == 256 else all_screens ^ 1 if command == 512 else command
        if serial:
            a.send('test-displays', peer=b.id, sid=sid, mask=command)

        def sample(p, pos):
            if view(p).get('phase') != 'active':
                raise RuntimeError('ended unexpectedly')
            return counts(p, pos, mask, serial)
        base = [p.wait(lambda: sample(p, pos), 'missing transition', 10) for p, pos in ((a, start), (b, other))]
        assert all(len(v) == count for v in base)
        for i, (p, pos) in enumerate(((a, start), (b, other))):
            def changing():
                now = sample(p, pos)
                if not now:
                    return None
                delta = [x-y for x, y in zip(now, base[i], strict=True)]
                assert all(v >= 0 if mask & (1 << j) else v == 0 for j, v in enumerate(delta))
                return delta if all(v >= 30 for j, v in enumerate(delta) if mask & (1 << j)) else None
            delta = p.wait(changing, 'frozen track', 8)
            assert view(p).get('sid') == sid and set(children(p.agent.pid)) == ids[i]
            samples.append(dict(serial=serial, mask=mask, role='host' if i else 'viewer', delta=delta))
        if serial and control:
            slot = (mask & -mask).bit_length()-1
            assert f'display-input {serial} {slot}\n' in b.events()[other:]
        if serial == 2:
            a.send('test-pulse-loss', peer=b.id, sid=sid, loss=True)
            for p, pos in ((a, start), (b, other)):
                p.wait(lambda: 'transport-hold' in p.events()[pos:], 'multi-display did not freeze', 9)
            time.sleep(.8)
            frozen = counts(a, start, mask, serial)
            time.sleep(1.2)
            assert frozen == counts(a, start, mask, serial)
            a.send('test-pulse-loss', peer=b.id, sid=sid, loss=False)
            for p, pos in ((a, start), (b, other)):
                p.wait(lambda: 'transport-back' in p.events()[pos:], 'multi-display did not recover', 8)
            a.wait(lambda: all(x >= y+15 for x, y in zip(counts(a, start, mask, serial),
                   frozen, strict=True)), 'not all joined displays resumed')
            clipboard(a, b)
            print('PASS joined session froze and recovered all tracks plus clipboard on same workers')
        if serial == 3 and requester:
            mark = len(b.events())
            requester.send('request-takeover', peer=b.id)
            give = a.wait(lambda: a.frame().get('takeover'), 'owner decision missing')
            assert give['sid'] == sid and give['peer'] == requester.id
            a.send('takeover-decision', **dict(give, relinquish=True))
            offer = phase(b, 'prompt', sid)
            assert 'handoff-paused' in b.events()[mark:] and offer['takeover']
            time.sleep(1.2)
            frozen = counts(a, start, mask, serial)
            time.sleep(1.3)
            assert frozen == counts(a, start, mask, serial)
            b.send('deny-view', peer=requester.id, sid=offer['sid'])
            b.wait(lambda: 'handoff-resumed' in b.events()[mark:], 'handoff refusal failed')
            requester.wait(lambda: view(requester).get('phase') in ('ended', 'failed'), 'stale requester')
            a.wait(lambda: all(x >= y+15 for x, y in zip(counts(a, start, mask, serial),
                   frozen, strict=True)), 'not all streams resumed after refusal')
            assert 'host-worker' not in b.events()[mark:] and 'role-committed' not in b.events()[mark:]
            print('PASS no overlapping control, denied takeover resumed every display')
        expected_windows = 1 if command == 256 else mask.bit_count()
        assert f'display-windows {serial} {expected_windows} {int(command == 256)}' in a.events()[start:]
        samples[-2].update(windows=expected_windows, joined=command == 256)
        print('transition', count, serial, mask, 'receiver / source', samples[-2]['delta'], samples[-1]['delta'])
    a.send('view', owner=a.id, peer=b.id, displays=count)
    a.wait(lambda: 'viewer-reused ' in a.events()[start:], 'same target did not reuse the Viewer')
    assert len(a.frame()['desktops']) == 1 and view(a).get('sid') == sid
    a.send('test-displays', peer=b.id, sid=sid, mask=0)
    for p in (a, b):
        p.wait(lambda: len(children(p.agent.pid)) == 1 and view(p).get('phase') != 'active', 'worker not reaped')
    print('PASS same session, single viewer and lease, per-track pause/reopen, last window release')
    return dict(count=count, control=control, relay=relay, samples=samples, pulse_recovery=True, clipboard=True, denied_takeover=bool(requester), stale_input_check=control)


def main():
    os.umask(0o077)
    path = WORK/'runs'/dt.datetime.now().strftime('mac-display-session-%Y%m%d-%H%M%S')
    path.mkdir()
    print(path)
    report = dict(complete=False, scope='Signed isolated macOS Agents and one Viewer/Host. Synthetic H.264 only, scripted consent, no OS input or personal content.',
                  sha256={name: sha(BIN/name) for name in ['AnkiDeskAgent', 'AnkiDeskHost', 'AnkiDeskViewer', 'ankideskd']}, runs=[])
    record(path, report)
    with Lab(relay=True) as lab:
        a = Peer(lab, 'controller', desktop=True, lifetime=300)
        b = Peer(lab, 'shared', desktop=True, lifetime=300)
        try:
            a.ready(b)
            b.ready(a)
            requester = Peer(lab, 'requester', desktop=True, lifetime=300)
            requester.ready(b)
            b.ready(requester)
            for count, control, relay in [(2, False, False), (3, True, True)]:
                report['runs'].append(exercise(a, b, count, control, relay, requester if control else None))
                record(path, report)
                time.sleep(1)
            a.restart()
            a.ready(b)
            b.ready(a)
            before = len(a.events())
            previous = view(b).get('sid')
            a.send('view', owner=a.id, peer=b.id, displays=3)
            pending = phase(b, 'prompt', previous)
            assert len(children(b.agent.pid)) == 1
            b.send('allow-view', peer=a.id, sid=pending['sid'])
            a.wait(lambda: 'display-windows 1 3 0' in a.events()[before:], 'saved layout not restored')
            assert not view(a)['control'] and view(a)['sid'] == pending['sid']
            a.send('test-displays', peer=b.id, sid=pending['sid'], mask=0)
            a.wait(lambda: len(children(a.agent.pid)) == 1, 'viewer not reaped')
            b.wait(lambda: len(children(b.agent.pid)) == 1, 'host not reaped')
            report['reopen_view_only'] = True
            print('PASS per-peer display mode restored after restart, new view-only consent, no input inherited')
        except Exception:
            for p in (a, b):
                print(p.root.name, view(p).get('phase'), [x for x in p.events().splitlines() if x.startswith(
                    ('view-', 'host-', 'viewer-', 'display-sample ', 'desktop ', 'failed', 'pong'))][-10:])
            raise
    report['complete'] = True
    record(path, report)


if __name__ == '__main__':
    main()
