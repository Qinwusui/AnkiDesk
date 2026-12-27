"""Opt-in, one-way desktop grants on isolated profiles. Pattern-only workers."""
import time
from desktop_check import invite, phase, view, decoded, negative
from lab import Lab
from signed_file import Peer


def cleared(a, b):
    for p, other in [(a, b), (b, a)]:
        phase(p, 'ended')
        p.ready(other)
    time.sleep(1.1)


def grant(a, b, control):
    key = invite(a, b)
    assert view(b)['canRemember'] and not view(b)['trusted']
    start = len(a.events())
    b.send('allow-control' if control else 'allow-view', remember=True, **key)
    for p in [a, b]:
        assert phase(p, 'active')['control'] == control
    a.wait(lambda: decoded(a, start) > 0, 'no frames on initial approval')
    expected = {a.id: 'control' if control else 'view'}
    assert b.frame()['trusted'] == expected and not a.frame()['trusted']
    assert a.id.encode() not in (b.profile/'device.sealed').read_bytes()
    b.send('end-view', **key)
    cleared(a, b)
    b.restart()
    a.ready(b)
    b.ready(a)
    assert b.frame()['trusted'] == expected
    # The other direction needs a separate explicit grant.
    opposite = invite(b, a)
    a.send('deny-view', remember=True, **opposite)
    phase(a, 'declined')
    phase(b, 'ended')
    assert not a.frame()['trusted']
    time.sleep(1.1)
    host = len(b.events())
    start = len(a.events())
    a.send('view', peer=b.id)
    for p in [a, b]:
        assert phase(p, 'active', opposite['sid'])['control'] == control
    assert view(b)['trusted']
    a.wait(lambda: decoded(a, start) > 0, 'no frames after reconnect')
    log = b.events()[host:]
    assert log.index('trust-preflight') < log.index('host-worker') < log.index('view-verified') < log.index('view-active')
    b.send('forget-all-trust', owner=a.id)
    time.sleep(.6)
    assert b.frame()['trusted'] == expected and view(b)['phase'] == 'active'
    b.send('forget-all-trust' if control else 'forget-trust', owner=b.id, peer=a.id)
    cleared(a, b)
    b.restart()
    b.ready(a)
    a.ready(b)
    assert not b.frame()['trusted']
    print('PASS signed', 'control' if control else 'view', 'grant, restart, direction, scope, owner and revocation')


def main():
    with Lab() as lab:
        a = Peer(lab, 'a', desktop=True)
        b = Peer(lab, 'b', desktop=True)
        a.ready(b)
        b.ready(a)
        try:
            grant(a, b, False)
            grant(a, b, True)
        except Exception:
            for peer in (a, b):
                print([line.split()[0] for line in peer.events().splitlines() if line.startswith(('view-', 'trust-', 'host-', 'viewer-'))][-24:])
            raise
        fresh = invite(a, b)
        b.send('deny-view', **fresh)
        phase(b, 'declined')
        phase(a, 'ended')
        a.shutdown()
        b.shutdown()
    negative()


if __name__ == '__main__':
    main()
