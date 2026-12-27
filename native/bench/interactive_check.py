"""Native Agent login/registration state machine against the disposable API."""
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess as sp
from lab import BIN, ROOT, Lab, wait_until, stop
from ui_check import register


def exercise(lab):
    base = lab.path/'fixture'
    base.mkdir(mode=0o700)
    profile = base/'profile'
    profile.mkdir(mode=0o700)
    for sub in ('home', 'tmp'):
        (profile/sub).mkdir(mode=0o700)
    (base/'fixture-only').touch()
    shutil.copy(BIN/'AnkiDeskAgent', base)
    shutil.copy(ROOT/'native/tests/interactive_peer.py', base/'AnkiDeskQt')
    (base/'AnkiDeskQt').chmod(0o700)
    (profile/'ca.pem').write_bytes(lab.ca.read_bytes())
    config = {'serverUrl': lab.url, 'frontend': 'qt',
              'interactive': True, 'identityStore': 'test-fd', 'labSeconds': 65}
    (profile/'test.json').write_text(json.dumps(config))
    key = secrets.token_bytes(32)
    log = base/'agent.log'
    seen = base/'observations'

    def launch():
        seen.write_text('')
        with log.open('wb') as f:
            p = sp.Popen([base/'AnkiDeskAgent', '--lab-config', profile/'test.json'], env=lab.env,
                         cwd=profile, stdin=sp.PIPE, stdout=f, stderr=f)
            p.stdin.write(key)
            p.stdin.close()
        lab.callback(stop, p)
        return p

    def send(op, email='', secret=''):
        msg = {'v': 1, 'op': op}
        if op != 'logout':
            msg.update(email=email, secret=secret)
        tmp = base/'msg'
        tmp.write_text(json.dumps(msg))
        tmp.replace(base/'request')

    def expect(name):
        def check():
            if agent.poll() is not None or 'ui-unavailable' in log.read_text():
                raise RuntimeError('unexpected exit '+log.read_text()[-250:])
            return any(x.startswith(name+' ') for x in seen.read_text().splitlines())
        wait_until(check, 'missing '+name, 12)

    agent = launch()
    expect('login')
    send('login', lab.email, 'wrong-test-password')
    expect('denied')
    assert not lab.devices() and not (profile/'device.sealed').exists()
    send('login', lab.email, lab.password)
    expect('online')
    devices = lab.devices()
    assert len(devices) == 1 and devices[0]['online']
    assert lab.password not in log.read_text()
    (profile/'stop').touch()
    assert agent.wait(15) == 0
    (profile/'stop').unlink()
    (base/'request').unlink(missing_ok=True)
    agent = launch()
    expect('online')
    assert 'restored' in log.read_text()
    assert lab.devices()[0]['id'] == devices[0]['id']
    local = devices[0]['id']
    extra = register(lab, 'same label', 'windows')
    other = register(lab, 'same label', 'macos')

    def frame():
        return json.loads((base/'current').read_text())

    def action(op, peer, nonce='', expected=None):
        serial = frame()['serial']
        tmp = base/'msg'
        tmp.write_text(json.dumps(dict(v=1, op=op, peer=peer, nonce=nonce)))
        tmp.replace(base/'request')

        def result():
            s = frame()
            if s['serial'] <= serial or s['status'] != 'online' or (expected and s.get('deviceNotice') != expected):
                return None
            return s
        return wait_until(result, 'device action '+op, 12)

    wait_until(lambda: len(frame()['devices']) == 3, 'device list refresh')
    for bad in (local, '../bad', '00000000-0000-4000-8000-000000000000'):
        assert 'revoke' not in action('prepare-revoke', bad, expected='stale')
    assert 'revoke' not in action('confirm-revoke', extra, 'no-grant', 'stale')
    first = action('prepare-revoke', extra)['revoke']
    assert first['peer'] == extra
    action('cancel-revoke', extra, first['nonce'])
    action('confirm-revoke', extra, first['nonce'], 'stale')
    second = action('prepare-revoke', extra)['revoke']
    assert second['nonce'] != first['nonce']
    action('confirm-revoke', other, second['nonce'], 'stale')
    action('confirm-revoke', extra, second['nonce'], 'stale')
    assert {d['id'] for d in lab.devices()} == {local, extra, other}
    final = action('prepare-revoke', extra)['revoke']
    action('confirm-revoke', extra, final['nonce'], 'revoked')
    assert {d['id'] for d in lab.devices()} == {local, other}
    action('confirm-revoke', other, final['nonce'], 'stale')
    assert {d['id'] for d in lab.devices()} == {local, other} and agent.poll() is None
    print('PASS revocation: local, invalid, unlisted, swapped, cancelled and replayed requests blocked; selected peer removed')
    send('logout')
    assert agent.wait(15) == 0
    assert (profile/'device.sealed').read_bytes() == b'\0'
    print('PASS interactive API: wrong login, explicit sign-in, restore, sign-out')
    agent = launch()
    expect('login')
    email = 'reg-'+secrets.token_hex(6)+'@example.invalid'
    secret = secrets.token_urlsafe(24)+'Ty4#'
    send('register', email, secret)
    expect('verify')

    def code():
        for line in (lab.path/'lab.log').read_text().splitlines():
            if email in line and '验证码是 ' in line:
                return re.search(r'验证码是 (\d{6})，', json.loads(line)['body'])[1]
    send('verify', email, wait_until(code, 'no verification message'))
    expect('online')
    assert secret not in log.read_text() and email not in log.read_text()
    assert 'online 1' in seen.read_text()
    send('logout')
    assert agent.wait(15) == 0
    print('PASS interactive API: registration, email verification, independent device list')


if __name__ == '__main__':
    os.umask(0o077)
    with Lab() as lab:
        exercise(lab)
