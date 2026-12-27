"""Short, isolated signed sessions. Never use an installed identity, real screen or OS input."""
import argparse
import contextlib
import datetime as dt
import os
import re
import secrets
import uuid
import time
from access_check import configure, connect, policy
from desktop_check import invite, phase, view
from inbox_check import accepted, authorize, grants, pending
from lab import BIN, Lab, WORK, wait_until
from signed_file import Peer
from transfer_check import sha
from trust_check import cleared
from ui_check import children
from view_cycles import record


@contextlib.contextmanager
def unwritable(peer):
    # Replace only our disposable lab record with a directory. Restoring the
    # last successful bytes models failure of the atomic file replacement.
    path = peer.profile/'device.sealed'
    safe = peer.profile/'saved-record'
    assert peer.root.parent == peer.lab.path and path.is_file() and not safe.exists()
    path.rename(safe)
    path.mkdir()
    try:
        yield safe
    finally:
        path.rmdir()
        safe.rename(path)


def markers(peer):
    return sorted(peer.profile.glob('trust-revoked-*'))


def remember(a, b, *, control=False, failed=False):
    a.ready(b)
    b.ready(a)
    key = invite(a, b)
    assert view(b)['canRemember'] and not view(b)['trusted']
    b.send('allow-control' if control else 'allow-view', remember=True, **key)
    for p in [a, b]:
        assert phase(p, 'active')['control'] == control
    if failed:
        b.wait(lambda: b.frame().get('trustNotice') == 'grant-failed', 'missing persistence warning')
        assert a.id not in b.frame()['trusted']
    else:
        assert b.frame()['trusted'][a.id] == ('control' if control else 'view')
    b.send('end-view', **key)
    cleared(a, b)


def withdraw(a, b, other, all_peers, crash):
    expected = {a.id:'control', other.id:'view'}
    for peer, control in [(a, True), (other, False)]:
        if peer.id not in b.frame()['trusted']:
            await_empty(b)
            remember(peer, b, control=control)
    assert b.frame()['trusted'] == expected
    before_a, before_b = view(a).get('sid'), view(b).get('sid')
    a.send('view', peer=b.id)
    sender = phase(a, 'active', before_a)
    receiver = phase(b, 'active', before_b)
    assert sender['control'] and receiver['trusted'] and sender['sid'] == receiver['sid']
    # Reject cross-owner commands; the actual revocation must stop the Host
    # even with a failed save. Do not close an unrelated device grant.
    b.send('forget-all-trust', owner=other.id)
    b.wait(lambda: not (b.root/'command').exists(), 'wrong owner not consumed')
    time.sleep(.25)
    assert b.frame()['trusted'] == expected and view(b)['phase'] == 'active'
    remaining = {} if all_peers else {other.id:'view'}
    with unwritable(b) as saved:
        b.send('forget-all-trust' if all_peers else 'forget-trust', owner=b.id, peer=a.id)
        b.wait(lambda: b.frame()['trusted'] == remaining and b.frame().get('trustNotice') == 'pending', 'failed revoke not visible')
        phase(b, 'ended')
        phase(a, 'ended')
        b.wait(lambda: len(children(b.agent.pid)) == 1, 'Host still alive')
        guard, = markers(b)
        assert guard.is_dir() and not guard.is_symlink() and not list(guard.iterdir())
        assert re.fullmatch('trust-revoked-[0-9a-f]{32}', guard.name)
        assert all(x.id not in guard.name and x.id.encode() not in saved.read_bytes() for x in (a,b,other))
        if crash:
            b.agent.kill()
            b.agent.wait(timeout=8)
            b.wait_offline()
            assert guard.is_dir()
    if crash:
        (b.root/'frame').unlink(missing_ok=True)
        b.launch(b.profile/'test.json')
    await_empty(b)
    b.ready(a)
    a.ready(b)
    assert b.frame()['trusted'] == remaining
    b.restart()
    b.ready(a)
    a.ready(b)
    assert b.frame()['trusted'] == remaining
    start = len(b.events())
    new = invite(a,b)
    assert not view(b)['trusted'] and 'host-worker' not in b.events()[start:]
    b.send('deny-view', **new)
    phase(b, 'declined')
    phase(a, 'ended')
    time.sleep(1.1)


def await_empty(peer):
    peer.wait(lambda: not markers(peer) and not peer.frame().get('trustNotice'), 'revocation did not persist', 10)


def readonly_failure(a, b):
    remember(a, b)
    assert os.getuid() and b.profile.parent == b.root and not b.profile.is_symlink()
    mode = b.profile.stat().st_mode & 0o777
    b.profile.chmod(0o500)
    try:
        b.send('forget-trust', owner=b.id, peer=a.id)
        b.wait(lambda: b.frame().get('trustNotice') == 'volatile', 'missing no-durable-write warning')
        assert not b.frame()['trusted'] and not markers(b)
    finally:
        b.profile.chmod(mode)
    await_empty(b)
    b.restart()
    b.ready(a)
    a.ready(b)
    assert not b.frame()['trusted']


def policy_failure(a, b):
    old, replacement = secrets.token_hex(16), secrets.token_hex(18)
    configure(b,old,True,False,False)
    with unwritable(b) as saved:
        request = str(uuid.uuid4())
        b.send('set-access', owner=b.id, request=request, accessValue=replacement, clear=False, required=False,
               input=True, remember=True, confirm=True)
        b.wait(lambda: policy(b).get('result') == 'save-failed', 'wrong password write result')
        assert policy(b)['saveRequest'] == request and policy(b)['saveStatus'] == 'save-failed'
        assert policy(b)['required'] and not policy(b)['input'] and not policy(b)['remember']
        assert all(value.encode() not in saved.read_bytes() and value not in str(b.frame()) for value in (old, replacement))
    # An unrelated subsequent write cannot persist a rejected policy.
    b.send('set-file-limits', owner=b.id, upload=524288, download=524288, rate=0, sid='', job='', peer='')
    b.wait(lambda: (b.frame().get('fileLimits') or {}).get('upload') == 524288, 'unrelated update missing')
    b.restart()
    b.ready(a)
    a.ready(b)
    assert policy(b)['required'] and not policy(b)['input']
    connect(a, b, replacement, valid=False)
    connect(a, b, old, control=False)
    configure(b, '', False, False, False)


def account_removal(a, b, c, lab):
    remember(a,b)
    remember(c,b)
    src = a.root/'consent.bin'
    src.write_bytes(os.urandom(8192))
    dest = b.root/'receipt'
    dest.mkdir()
    old = pending(a,b,src)
    offer = b.phase('offer',old)
    authorize(a,b,offer,dest)
    accepted(a,b,old)
    assert len(grants(b)) == 1 and grants(b)[0]['peer'] == a.id
    a.shutdown()
    a.wait_offline()
    b.wait(lambda: any(x['id'] == a.id and not x['online'] for x in b.frame()['devices']), 'peer not offline')
    assert a.id in b.frame()['trusted'] and grants(b)
    b.restart()
    b.ready(c)
    assert a.id in b.frame()['trusted'] and grants(b)
    (b.profile/'close-ui').touch()
    b.wait(lambda: not children(b.agent.pid), 'management window not closed')
    with unwritable(b):
        lab.call('/v1/devices/'+a.id, token=lab.observer['access_token'], method='DELETE')
        b.wait(lambda: a.id not in {d['id'] for d in lab.devices()}, 'removal did not reach server')
        # Both independent withdrawals must run with the management UI closed.
        b.wait(lambda: markers(b) and list(b.profile.glob('inbox-revoked-*')), 'missing background withdrawals')
        assert not children(b.agent.pid)
    b.wait(lambda: not markers(b) and not list(b.profile.glob('inbox-revoked-*')), 'background recovery failed')
    assert not children(b.agent.pid)
    (b.profile/'open-ui').touch()
    b.ready(c)
    b.wait(lambda: b.frame()['trusted']=={c.id:'view'} and not grants(b), 'orphaned grant')
    b.restart()
    b.ready(c)
    assert b.frame()['trusted']=={c.id:'view'} and not grants(b) and sha(src)==sha(dest/src.name)


def main():
    if not __debug__:
        raise RuntimeError('assertions required')
    ap = argparse.ArgumentParser()
    ap.add_argument('--mode', choices=['withdraw', 'membership', 'policy', 'all'], default='all')
    mode = ap.parse_args().mode
    os.umask(0o077)
    out = WORK/'runs'/dt.datetime.now().strftime('mac-permission-storage-%Y%m%d-%H%M%S')
    out.mkdir()
    print(out)
    report = dict(complete=False, mode=mode, scope='Disposable test profiles and lab-only synthetic media',
                  sha256={n:sha(BIN/n) for n in ('AnkiDeskAgent','AnkiDeskViewer','AnkiDeskHost','AnkiDeskTransfer','ankideskd')}, cases=[])
    def passed(name):
        report['cases'].append(name)
        record(out,report)
        print('PASS',name,flush=True)
    record(out,report)
    with Lab() as lab:
        a,b,c = [Peer(lab,n,desktop=True,lifetime=300) for n in ('viewer','owner','other')]
        a.ready(b);b.ready(a);c.ready(b);b.ready(c)
        if mode in ('all','withdraw'):
            with unwritable(b):
                remember(a,b,failed=True)
            b.restart();b.ready(a);a.ready(b)
            assert not b.frame()['trusted']
            passed('failed pin kept one approved session only')
            for all_peers,crash in [(False,True),(True,False),(False,False),(True,True)]:
                withdraw(a,b,c,all_peers,crash)
                passed(('all' if all_peers else 'single')+' withdrawal: '+('crash' if crash else 'retry'))
            readonly_failure(a,b)
            passed('read-only storage warned; retry committed before restart')
        if mode in ('all','policy'):
            policy_failure(a,b)
            passed('password write failed: old policy retained after unrelated save and cold restore')
        if mode in ('all','membership'):
            account_removal(a,b,c,lab)
            passed('offline retained; removed peer lost trust and inbox; other peer and received file preserved')
        else:
            a.shutdown()
        b.shutdown();c.shutdown()
    report['complete']=True
    record(out,report)


if __name__=='__main__':
    main()
