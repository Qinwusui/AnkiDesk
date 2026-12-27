"""Blocked enrollment and restore with a fake key source and real private WSS."""
import datetime as dt
import json
import os
import secrets
import shutil
import subprocess as sp
from lab import ROOT, BIN, WORK, Lab, stop, wait_until
from view_cycles import record
from transfer_check import sha


def exercise(lab):
    root = lab.path/'key-flow'
    profile = root/'profile'
    for name in ('home','tmp'):
        (profile/name).mkdir(parents=True)
    (root/'fixture-only').touch()
    shutil.copyfile(ROOT/'native/tests/file_ui_peer.py', root/'AnkiDeskQt')
    (root/'AnkiDeskQt').chmod(0o700)
    shutil.copyfile(lab.ca,profile/'ca.pem')
    (profile/'test.json').write_text(json.dumps(dict(serverUrl=lab.url, frontend='qt', interactive=True,
                                                     identityStore='test-fd', labSeconds=40)))
    key = secrets.token_bytes(32)
    seal = profile/'device.sealed'
    device = None
    for cycle in ('enroll','cancel','restore'):
        before = sha(seal) if seal.exists() else None
        for name in ('fixture-retry','online','stop'):
            (profile/name).unlink(missing_ok=True)
        frame = root/'frame'
        frame.unlink(missing_ok=True)
        events = root/'events'
        with events.open('wb') as output:
            proc = sp.Popen([BIN/'test-keychain-flow'], cwd=profile, env=lab.env, stdin=sp.PIPE,
                            stdout=output, stderr=output)
        lab.callback(stop,proc)
        proc.stdin.write(key)
        proc.stdin.close()

        def wait_for(status):
            def current():
                if proc.poll() is not None:
                    raise RuntimeError('key fixture exited: '+str(proc.returncode))
                snapshot = json.loads(frame.read_text())
                if snapshot['status'] == status and (status != 'pending' or snapshot.get('keychainBlocked')):
                    return snapshot
            return wait_until(current, 'no frontend state: '+status, timeout=15)

        if cycle == 'enroll':
            wait_for('login')
            command = root/'login.tmp'
            command.write_text(json.dumps(dict(v=1,op='login',email=lab.email,secret=lab.password)))
            command.replace(root/'command')
        blocked = wait_for('pending')
        assert blocked['devices'] == [] and blocked['keychainBlocked'] is True
        assert not (profile/'online').exists() and not (root/'command').exists()
        assert (sha(seal) if seal.exists() else None) == before
        assert ('signed-in' in events.read_text().splitlines()) == (cycle == 'enroll')
        devices = lab.devices()
        assert [d['id'] for d in devices] == ([device] if device else []) and not any(d['online'] for d in devices)
        if cycle == 'cancel':
            (profile/'stop').touch()
            assert proc.wait(timeout=12) == 3 and sha(seal) == before
            assert not (profile/'online').exists() and 'restored' not in events.read_text().splitlines()
            print('PASS stopped while locked, sealed profile unchanged')
            continue
        (profile/'fixture-retry').touch()
        assert not wait_for('online').get('keychainBlocked')
        wait_until(lambda: 'pong' in events.read_text().splitlines(), 'missing signed pong')
        current, = lab.devices()
        assert current['online'] and (device is None or current['id'] == device)
        device = current['id']
        assert ('restored' in events.read_text().splitlines()) == (cycle == 'restore')
        (profile/'stop').touch()
        assert proc.wait(timeout=12) == 0 and sha(seal) != before
        wait_until(lambda: not lab.devices()[0]['online'], 'still online')
        print('PASS', cycle, 'blocked until local retry; signed connection and single identity')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('requires checks')
    os.umask(0o077)
    path = WORK/'runs'/dt.datetime.now().strftime('mac-key-flow-%Y%m%d-%H%M%S')
    path.mkdir()
    print(path)
    report = dict(complete=False, scope='private account, simulated key and tray, IPC driver, no OS Keychain',
                  sha256={name:sha(BIN/name) for name in ('test-keychain-flow','edge','ankideskd')})
    record(path,report)
    with Lab() as instance:
        exercise(instance)
    report.update(complete=True, no_early_enrollment=True, preserved_on_cancel=True, signed_restore=True)
    record(path,report)
