"""Only temporary signed test devices and fresh destinations inside their own lab roots."""
import datetime as dt
import os
import time
from lab import Lab, WORK, BIN
from signed_file import Peer
from transfer_check import sha
from view_cycles import record
from ui_check import children


def task(p): return p.frame().get('transfer') or {}


def grants(p): return p.frame().get('inboxGrants') or []


def pending(a, b, path, **flags):
    a.ready(b)
    b.ready(a)
    old = task(b).get('sid')
    a.send('send-file', peer=b.id, path=str(path), **flags)
    return old


def accepted(a, b, old):
    got = b.phase('complete', old)
    a.phase('complete', old)
    a.ready(b)
    b.ready(a)
    return got


def authorize(a, b, offer, dest, **changes):
    command = dict(owner=b.id, peer=a.id, sid=offer['sid'], job=offer['job'], directory=str(dest),
                   nonce=offer['inboxNonce'], confirmed=True, inboxGiB=1)
    b.send('accept-file', **(command | changes))


def exercise(a, b, c):
    # WSS authentication precedes the independent frontend's first model.
    for peer, other in ((a, b), (b, a), (c, b)):
        peer.ready(other)
    assert not grants(b)
    dest = b.root/'专用收件目录'
    dest.mkdir()
    src = a.root/'first.bin'
    src.write_bytes(os.urandom(32771))
    old = pending(a, b, src)
    ask = b.phase('offer', old)
    assert ask['peer'] == a.id and ask['inboxNonce'] and not list(dest.iterdir())
    for changes in [dict(owner=c.id), dict(peer=c.id), dict(nonce='stale'), dict(confirmed=False), dict(inboxGiB=0)]:
        authorize(a, b, ask, dest, **changes)
        b.wait(lambda: not (b.root/'command').exists(), 'driver did not consume')
        time.sleep(.25)
        assert not grants(b) and task(b)['phase'] == 'offer' and not list(dest.iterdir())
    occupied = b.root/'occupied'
    occupied.mkdir()
    (occupied/'old').write_text('untouched')
    authorize(a, b, ask, occupied)
    b.wait(lambda: task(b).get('inboxReason') == 'directory', 'allowed a non-empty automatic inbox')
    assert not grants(b) and not (occupied/src.name).exists() and (occupied/'old').read_text() == 'untouched'
    fresh = task(b)
    assert fresh['inboxNonce'] != ask['inboxNonce']
    # Force the private profile replacement to fail before any approval.
    sealed = b.profile/'device.sealed'
    saved = b.profile/'profile-backup'
    sealed.rename(saved)
    sealed.mkdir()
    try:
        authorize(a, b, fresh, dest)
        b.wait(lambda: task(b).get('inboxReason') == 'save', 'failed grant save did not fall back')
        assert not grants(b) and not list(dest.iterdir())
    finally:
        sealed.rmdir()
        saved.rename(sealed)
    ask = task(b)
    assert ask['inboxNonce'] != fresh['inboxNonce']
    print('PASS non-empty inbox and failed vault save both returned to manual without publishing data')
    authorize(a, b, ask, dest)
    assert not accepted(a, b, old)['automatic']
    grant, = grants(b)
    assert grant['quota'] == 1 << 30 and grant['used'] == 0 and grant['peer'] == a.id
    assert sha(src) == sha(dest/src.name)
    assert str(dest) not in str(b.frame()) and str(dest).encode() not in (b.profile/'device.sealed').read_bytes()
    print('PASS consent bound to user, peer, job, session, nonce, folder; initial manual approval uncharged')
    b.restart()
    b.ready(a)
    a.ready(b)
    assert grants(b) == [grant]
    old = pending(a, b, src, forceRelay=True)
    assert accepted(a, b, old)['automatic'] and sha(src) == sha(dest/'first (1).bin')
    charged = src.stat().st_size
    assert grants(b)[0]['used'] == charged
    foreign = c.root/'foreign.bin'
    foreign.write_bytes(b'not allowed')
    old = pending(c, b, foreign)
    offer = b.phase('offer', old)
    assert offer['peer'] == c.id and not (dest/foreign.name).exists()
    b.send('decline-file', sid=offer['sid'], job=offer['job'])
    b.phase('declined', old)
    c.ready(b)
    b.ready(c)
    print('PASS restart and TURN/UDP auto receipt, same-name collision and different sender remains manual')
    old = task(b)['sid']
    prev = task(a)['sid']
    before = set(dest.iterdir())
    (b.profile/'close-ui').touch()
    b.wait(lambda: not children(b.agent.pid), 'receiver UI did not close')
    (b.root/'frame').unlink(missing_ok=True)
    folder = a.root/'bundle'
    (folder/'empty').mkdir(parents=True)
    sample = folder/'nested.bin'
    sample.write_bytes(os.urandom(328356))
    other = a.root/'additional.txt'
    other.write_text('收件测试')
    a.send('send-file', peer=b.id, path=str(folder), additional=[str(other)], paste=True)
    review = a.phase('confirming', prev)
    assert review['destination'] == dest.name and str(dest.parent) not in str(review)
    assert before == set(dest.iterdir()) and not (b.root/'frame').exists()
    a.send('confirm-path', peer=b.id, sid=review['sid'], job=review['job'], nonce=review['nonce'])
    a.phase('complete', prev)
    b.wait(lambda: not children(b.agent.pid), 'receiver worker or unexpected UI still running')
    assert not (b.root/'frame').exists() and (dest/folder.name/'empty').is_dir()
    assert sha(sample) == sha(dest/folder.name/sample.name) and sha(other) == sha(dest/other.name)
    (b.profile/'open-ui').touch()
    b.ready(a)
    assert b.phase('complete', old)['automatic']
    charged += sample.stat().st_size + other.stat().st_size
    assert grants(b)[0]['used'] == charged
    print('PASS UI stayed closed, folder + second file paste waited for sender confirmation and matched both SHA-256')
    original = b.root/'retained'
    dest.rename(original)
    dest.mkdir()
    old = pending(a, b, src)
    offer = b.phase('offer', old)
    assert offer['inboxReason'] == 'directory' and not list(dest.iterdir()) and grants(b)[0]['used'] == charged
    b.send('decline-file', sid=offer['sid'], job=offer['job'])
    b.phase('declined', old)
    a.ready(b)
    b.ready(a)
    dest.rmdir()
    dest.symlink_to(original, target_is_directory=True)
    old = pending(a, b, src)
    offer = b.phase('offer', old)
    assert offer['inboxReason'] == 'directory' and not (dest/'first (2).bin').exists()
    b.send('decline-file', sid=offer['sid'], job=offer['job'])
    b.phase('declined', old)
    a.ready(b)
    b.ready(a)
    dest.unlink()
    original.rename(dest)
    print('PASS replaced directory and symlink did not receive data or consume quota')
    huge = a.root/'over-limit.bin'
    with huge.open('wb') as f:
        f.truncate(1 << 30)
    old = pending(a, b, huge)
    offer = b.phase('offer', old)
    assert offer['inboxReason'] == 'quota' and not (dest/huge.name).exists() and grants(b)[0]['used'] == charged
    b.send('decline-file', sid=offer['sid'], job=offer['job'])
    b.phase('declined', old)
    a.ready(b)
    b.ready(a)
    huge.unlink()
    print('PASS 1 GiB sparse offer above remaining daily quota prompted instead of auto approval')
    large = a.root/'resume.bin'
    large.write_bytes(os.urandom((5 << 20)+7))
    old = pending(a, b, large, rate=1 << 20)
    first = b.phase('receiving', old)
    assert first['automatic']
    b.wait(lambda: task(b).get('bytes', 0) > 500000, 'no file progress')
    a.send('pause-file', sid=first['sid'])
    paused = a.phase('paused', old)
    assert paused['job'] == first['job']
    a.ready(b)
    b.ready(a)
    part, = dest.glob('.ankidesk-*/0.part')
    offset = part.stat().st_size
    assert 0 < offset < large.stat().st_size
    charged += large.stat().st_size
    assert grants(b)[0]['used'] == charged
    b.restart()
    b.ready(a)
    a.ready(b)
    a.send('resume-file', job=paused['job'])
    second = accepted(a, b, first['sid'])
    assert second['automatic'] and second['job'] == first['job'] and grants(b)[0]['used'] == charged
    assert sha(large) == sha(dest/large.name) and f'file-cursor {offset}' in b.events()
    print('PASS receiver restart, exact prefix and no duplicate charge', offset)
    old = pending(a, b, large, rate=1 << 20)
    now = b.phase('receiving', old)
    for change in [dict(revision='stale'), dict(revision=5), dict(confirmed='true'), dict(confirmed=False, removed=True)]:
        b.send('revoke-inbox', **(dict(owner=b.id, peer=a.id, revision=grant['revision'], confirmed=True) | change))
        b.wait(lambda: not (b.root/'command').exists(), 'driver did not consume revoke')
        time.sleep(.18)
        assert grants(b) and task(b)['phase'] == 'receiving'

    b.wait(lambda: task(b).get('bytes', 0) > 300000, 'no automatic writes')
    assert grants(b) and now['automatic']
    sealed.rename(saved)
    sealed.mkdir()
    marker = b.profile/('inbox-revoked-'+grant['revision'])
    try:
        b.send('revoke-inbox', owner=b.id, peer=a.id, revision=grant['revision'], confirmed=True)
        b.wait(lambda: not grants(b) and task(b).get('phase') == 'cancelled', 'automatic receipt not stopped')
        assert marker.is_dir() and b.frame()['inboxNotice'] == 'failed'
    finally:
        sealed.rmdir()
        saved.rename(sealed)
    b.wait(lambda: not marker.exists() and b.frame().get('inboxNotice') == 'revoked', 'revoke retry failed')
    b.wait(lambda: len(children(b.agent.pid)) == 1, 'worker still running')
    assert not (dest/'resume (1).bin').exists()
    a.wait(lambda: len(children(a.agent.pid)) == 1, 'sender worker still running')
    a.wait(lambda: task(a).get('phase') in ('paused', 'failed',
           'cancelled', 'interrupted'), 'sender terminal status absent')
    if task(a)['phase'] == 'paused':
        a.send('discard-file', job=now['job'])
        a.wait(lambda: task(a).get('phase') == 'cancelled', 'sender checkpoint not discarded')
        a.ready(b)
    b.restart()
    b.ready(a)
    a.ready(b)
    assert not grants(b)
    old = pending(a, b, src)
    ask = b.phase('offer', old)
    print('PASS malformed/stale revocation denied; correct revocation stopped worker despite save failure, retried and persisted')
    second_dir = b.root/'second-inbox'
    second_dir.mkdir()
    authorize(a, b, ask, second_dir)
    assert not accepted(a, b, old)['automatic']
    revision = grants(b)[0]['revision']
    assert revision != grant['revision']
    # Simulate a process loss after recording revocation, before committing the new profile.
    marker = b.profile/('inbox-revoked-'+revision)
    marker.mkdir()
    b.restart()
    b.ready(a)
    a.ready(b)
    assert not grants(b) and not marker.exists()
    old = pending(a, b, src)
    ask = b.phase('offer', old)
    b.send('decline-file', sid=ask['sid'], job=ask['job'])
    b.phase('declined', old)
    assert not (second_dir/'first (1).bin').exists()
    print('PASS incomplete save at restart did not reinstate a revoked grant')
    return dict(charged=charged, offset=offset, manual_declined_above_limit=True, substitution_denied=True, revoke_cancelled=True, hash_equal=True, closed_ui_paste=True, rejected_dirty_folder=True, revoke_save_retry=True, interrupted_revoke_restored=False)


def main():
    os.umask(0o077)
    path = WORK/'runs'/dt.datetime.now().strftime('mac-inbox-%Y%m%d-%H%M%S')
    path.mkdir()
    print(path)
    report = dict(complete=False, scope='Three isolated Mac Agents, own temporary user and synthetic files only', sha256={
                  n: sha(BIN/n) for n in ('AnkiDeskAgent', 'AnkiDeskTransfer', 'ankideskd')})
    record(path, report)
    with Lab(relay=True) as lab:
        a, b, c = [Peer(lab, n, lifetime=300) for n in ('sender', 'receiver', 'other')]
        try:
            report['result'] = exercise(a, b, c)
        except Exception:
            for p in (a, b, c):
                print(p.root.name, task(p).get('phase') if (p.root/'frame').exists() else 'no model', [l for l in p.events(
                ).splitlines() if l.startswith(('file-', 'ui-closed', 'restored'))][-7:])
            raise
    report['complete'] = True
    record(path, report)


if __name__ == '__main__':
    main()
