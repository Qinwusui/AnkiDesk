"""Desktop access policy: isolated identities, test-only video, no personal data."""
import os
import secrets
import time
import uuid
from desktop_check import view, phase, decoded, invite
from signed_file import Peer
from lab import Lab
from ui_check import children


def policy(peer):
    return peer.frame().get('access') or {}


def configure(b, value, force, control, trust, expected='saved'):
    serial = b.wait(lambda: b.frame().get('serial'), 'missing initial UI snapshot')
    b.send('set-access', owner=b.id, accessValue=value, clear=not value, required=force,
           input=control, remember=trust, confirm=True)
    b.wait(lambda: b.frame()['serial'] > serial and policy(b).get('result') == expected and
           not (b.root/'command').exists(), 'settings not acknowledged')
    if expected == 'saved':
        assert all(policy(b)[k] == v for k, v in [('required', force), ('input', control),
                   ('configured', bool(value)), ('remember', trust)])
        assert not b.frame()['trusted']
    if value:
        assert value not in str(b.frame()) and value.encode() not in (b.profile/'device.sealed').read_bytes()


def code(b):
    request = str(uuid.uuid4())
    b.send('rotate-code', owner=b.id, request=request)
    current = b.wait(lambda: policy(b) if policy(b).get('request') == request else None, 'missing single-use code')
    digits = current['digits']
    assert len(digits) == 8 and digits.isdigit() and current['temporary']
    assert digits.encode() not in (b.profile/'device.sealed').read_bytes()
    return digits


def connect(a, b, value, *, temporary=False, valid=True, control=False, remembered=False, blocked=False):
    before = view(a).get('sid')
    start, host = len(a.events()), len(b.events())
    a.send('view', peer=b.id, owner=a.id, accessValue=value, temporary=temporary)
    a.wait(lambda: view(a).get('sid') not in [None, before], 'new attempt missing')
    if not valid:
        a.wait(lambda: view(a).get('phase') in ('ended', 'failed', 'access-failed'), 'bad credential not denied')
        a.ready(b)
        b.ready(a)
        assert 'view-verified' not in b.events()[host:] and 'view-active' not in a.events()[start:]
        if blocked:
            assert 'host-worker' not in b.events()[host:] and 'viewer-worker' not in a.events()[start:]
    else:
        session = phase(a, 'active', before)
        dest = phase(b, 'active', before)
        assert session['control'] == control and session['sid'] == dest['sid'] and dest['passwordMode']
        assert bool(b.frame()['trusted']) == remembered
        a.wait(lambda: decoded(a, start) > 0, 'no frames')
        b.send('set-access', owner=b.id, accessValue=secrets.token_hex(14), required=False,
               input=True, remember=True, confirm=True)
        b.wait(lambda: policy(b).get('result') == 'busy', 'policy changed during active session')
        b.send('end-view', sid=session['sid'], peer=a.id)
        phase(a, 'ended')
        phase(b, 'ended')
        a.ready(b)
        b.ready(a)
    assert all(value not in p.events() and value not in str(p.frame()) for p in [a, b])
    time.sleep(1.15)


def exercise():
    os.umask(0o077)
    with Lab() as lab:
        a, b = [Peer(lab, n, desktop=True, lifetime=320) for n in ('caller', 'host')]
        a.ready(b)
        b.ready(a)
        first, second = '临时测试-'+secrets.token_hex(14), secrets.token_hex(17)
        configure(b, 'short!x', False, False, False, 'invalid')
        configure(b, first, False, False, True)
        issue = code(b)
        connect(a, b, issue, temporary=True)
        assert not policy(b)['temporary']
        connect(a, b, issue, temporary=True, valid=False)
        print('PASS temporary: one use, no trust or implicit control; replay refused')
        connect(a, b, first, remembered=True)
        assert b.frame()['trusted'] == {a.id: 'view'}
        b.restart()
        b.ready(a)
        a.ready(b)
        assert policy(b)['configured'] and b.frame()['trusted'] == {a.id: 'view'}
        configure(b, second, True, True, False)
        stale = code(b)
        b.restart()
        b.ready(a)
        a.ready(b)
        assert policy(b)['required'] and not policy(b)['temporary'] and not b.frame()['trusted']
        print('PASS sealed restart, replacement clears grants, temporary codes not persisted')
        prior = view(a).get('sid')
        mark = len(b.events())
        a.send('view', peer=b.id)
        phase(a, 'password-required', prior)
        a.ready(b)
        b.ready(a)
        assert 'host-worker' not in b.events()[mark:]
        time.sleep(1.2)
        connect(a, b, stale, temporary=True, valid=False)
        connect(a, b, first, valid=False)
        connect(a, b, second, control=True)
        assert not b.frame()['trusted']
        print('PASS force mode: correct permanent proof, previous one rejected, no saved exception')
        for i in range(3):
            connect(a, b, secrets.token_hex(16), valid=False)
        connect(a, b, second, valid=False, blocked=True)
        assert view(b)['phase'] == 'locked'
        print('PASS repeated failures lock out before worker creation')
        time.sleep(5)
        connect(a, b, second, control=True)
        configure(b, '', False, False, False)
        denied = invite(a, b)
        b.send('deny-view', **denied)
        phase(a, 'ended')
        assert len(children(b.agent.pid)) == 1
        print('PASS correct recovery after cooldown; removal restores explicit local approval')
        for p in [a, b]:
            p.shutdown()


if __name__ == '__main__':
    exercise()
