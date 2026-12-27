"""Validate encrypted identity rotation against the real isolated server without touching login Keychain."""
import contextlib
import json
import os
import secrets
import subprocess
from lab import Lab, BIN, stop, wait_until


def verify(lab):
    profile = lab.path/'restore'
    profile.mkdir(mode=0o700)
    (profile/'ca.pem').write_bytes(lab.ca.read_bytes())
    cfg = lab.bootstrap() | {'identityStore': 'test-fd', 'labSeconds': 60}
    connection = profile/'test.json'
    connection.write_text(json.dumps(cfg))
    record = profile/'device.sealed'
    secret = secrets.token_bytes(32)

    @contextlib.contextmanager
    def launch(key=secret):
        log = profile/('events-'+secrets.token_hex(4))
        with log.open('wb') as f:
            proc = subprocess.Popen([BIN/'AnkiDeskAgent', '--lab-config', connection],
                                    cwd=profile, env=lab.env, stdout=f, stderr=f, stdin=subprocess.PIPE)
            try:
                proc.stdin.write(key)
                proc.stdin.close()
                yield proc, log
            finally:
                stop(proc)

    def signin(expected):
        with launch() as (proc, log):
            wait_until(lambda: 'pong' in log.read_text() or proc.poll() is not None, 'login timeout')
            if proc.poll() is not None or expected not in log.read_text():
                raise RuntimeError('identity not validated: '+log.read_text()[:240])
            assert record.is_file() and record.stat().st_mode & 0o077 == 0
            assert not any(s in record.read_bytes()
                           for s in [secret, lab.password.encode(), lab.email.encode()])
            devices = lab.devices()
            assert len(devices) == 1 and devices[0]['online']
            with launch() as (second, _):
                assert second.wait(10) == 3, 'duplicate instance not blocked'
            assert proc.poll() is None
            (profile/'stop').touch()
            assert proc.wait(10) == 0
            (profile/'stop').unlink()
            wait_until(lambda: not lab.devices()[0]['online'], 'offline timeout')
            return devices[0]['id']

    did = signin('signed-in')
    first = record.read_bytes()
    del cfg['password']
    connection.write_text(json.dumps(cfg))
    assert signin('restored') == did
    assert record.read_bytes() != first
    print('PASS restart without password, same device and user, rotation, single-instance lock')
    old = record.read_bytes()
    stop(lab.edge)
    with launch() as (proc, log):
        wait_until(lambda: log.read_text().count('retrying') >= 2, 'no cold reconnect')
        assert proc.poll() is None and record.read_bytes() == old and 'online' not in log.read_text()
        (profile/'stop').touch()
        assert proc.wait(6) == 0 and record.read_bytes() == old
        (profile/'stop').unlink()
    with launch() as (proc, log):
        wait_until(lambda: 'retrying' in log.read_text(), 'expected offline start')
        assert record.read_bytes() == old
        lab.start_edge()
        wait_until(lambda: 'pong' in log.read_text(), 'offline restore did not recover')
        devices = lab.devices()
        assert proc.poll() is None and len(devices) == 1 and devices[0]['id'] == did and devices[0]['online']
        assert 'restored' in log.read_text() and 'signed-in' not in log.read_text() and record.read_bytes() != old
        (profile/'stop').touch()
        assert proc.wait(10) == 0
        (profile/'stop').unlink()
        wait_until(lambda: not lab.devices()[0]['online'], 'offline timeout')
    print('PASS offline cold start: exit during backoff; same process and identity restored after TLS recovery')
    valid = record.read_bytes()
    with launch(secrets.token_bytes(32)) as (proc, _):
        assert proc.wait(10) == 3 and record.read_bytes() == valid
    record.write_bytes(valid[:-1]+bytes([valid[-1] ^ 1]))
    with launch() as (proc, _):
        assert proc.wait(10) == 3 and record.read_bytes() != valid
    record.write_bytes(valid)
    connection.write_text(json.dumps(cfg | {'email': 'changed@example.invalid'}))
    with launch() as (proc, _):
        assert proc.wait(10) == 3 and record.read_bytes() == valid
    print('PASS wrong key, tampered profile and changed account rejected')
    connection.write_text(json.dumps(cfg))
    lab.call('/v1/devices/'+did, token=lab.observer['access_token'], method='DELETE')
    with launch() as (proc, log):
        assert proc.wait(12) == 3 and 'online' not in log.read_text() and lab.devices() == []
    connection.write_text(json.dumps(cfg | {'password': lab.password}))
    with launch() as (proc, log):
        assert proc.wait(12) == 3 and 'signed-in' not in log.read_text() and lab.devices() == []
    print('PASS offline revocation does not recreate the device')


if __name__ == '__main__':
    with Lab() as lab:
        verify(lab)
