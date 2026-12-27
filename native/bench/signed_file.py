"""Two isolated native Agents and separate Transfer processes on the real Go stack."""
import datetime as dt
import json
import os
from pathlib import Path
import shutil
import secrets
import subprocess as sp
import time
from lab import Lab, WORK, BIN, ROOT, wait_until, stop
from transfer_check import sha
from ui_check import children


class Peer:
    def __init__(self, lab, label, origin=None, *, desktop=False, lifetime=220, lock_baseline=True):
        self.root = lab.path/label
        self.root.mkdir()
        self.profile = self.root/'profile'
        self.profile.mkdir()
        for sub in ('tmp', 'home'):
            (self.profile/sub).mkdir()
        for name in ['AnkiDeskAgent', 'AnkiDeskTransfer']:
            shutil.copy(BIN/name, self.root/name)
        if desktop:
            for name in ('AnkiDeskHost', 'AnkiDeskViewer'):
                binary = self.root/name
                shutil.copy(BIN/name, binary)
                if sp.check_output([binary, '--worker-info'], text=True, timeout=5).strip() != 'lab-pattern-only':
                    raise RuntimeError('Only pattern workers may be driven by the test harness')
        shutil.copy(ROOT/'native/tests/file_ui_peer.py', self.root/'AnkiDeskQt')
        (self.root/'AnkiDeskQt').chmod(0o700)
        (self.root/'fixture-only').touch()
        (self.profile/'ca.pem').write_bytes(lab.ca.read_bytes())
        self.lab = lab
        self.key = secrets.token_bytes(32)
        config = self.profile/'test.json'
        config.write_text(json.dumps(lab.bootstrap() | {
                          'labSeconds': lifetime, 'frontend': 'qt', 'identityStore': 'test-fd', 'lockBaseline': lock_baseline}))
        if origin:
            data = json.loads(config.read_text())
            data['serverUrl'] = origin
            config.write_text(json.dumps(data))
        before = {d['id'] for d in lab.devices()}
        self.log = self.root/'agent.log'
        self.launch(config)
        self.id, = [d['id'] for d in lab.devices() if d['id'] not in before and d['online']]

    def launch(self, config):
        lab = self.lab
        pongs = self.events().splitlines().count('pong') if self.log.is_file() else 0
        with self.log.open('ab') as stream:
            self.agent = sp.Popen([self.root/'AnkiDeskAgent', '--lab-config', config], cwd=self.profile, env=lab.env,
                                  stdin=sp.PIPE, stdout=stream, stderr=stream)
            self.agent.stdin.write(self.key)
            self.agent.stdin.close()
        lab.callback(stop, self.agent)
        self.wait(lambda: self.events().splitlines().count('pong') > pongs, 'no signed pong')
        (self.profile/'open-ui').touch()

    def restart(self):
        self.shutdown()
        self.wait_offline()
        (self.profile/'stop').unlink()
        (self.root/'frame').unlink(missing_ok=True)
        config = self.profile/'test.json'
        data = json.loads(config.read_text())
        data.pop('password', None)
        config.write_text(json.dumps(data))
        self.launch(config)
        assert 'restored' in self.events() and any(
            x['id'] == self.id and x['online'] for x in self.lab.devices())

    def wait_offline(self):
        wait_until(lambda: not any(x['id'] == self.id and x['online']
                   for x in self.lab.devices()), 'still online')

    def events(self): return self.log.read_text(errors='replace')
    def frame(self): return json.loads((self.root/'frame').read_text())

    def wait(self, predicate, why, seconds=22):
        def alive():
            if self.agent.poll() is not None:
                raise RuntimeError('agent exited')
            return predicate()
        return wait_until(alive, why, seconds)

    def send(self, op, **values):
        if op == 'send-file':
            values.setdefault('owner', self.id)
        tmp = self.root/'in.tmp'
        tmp.write_text(json.dumps(dict(v=1, op=op, **values)))
        tmp.replace(self.root/'command')

    def phase(self, name, old):
        def check():
            t = self.frame().get('transfer') or {}
            if t.get('sid') == old:
                return None
            if t.get('phase') == name:
                return t
            if t.get('phase') in ('auth-failed', 'failed', 'declined', 'interrupted'):
                raise RuntimeError('unexpected transfer phase: '+t['phase'])
        return self.wait(check, 'missing phase: '+name, 32)

    def ready(self, peer):
        self.wait(lambda: any(d.get('id') == peer.id and d['online']
                  for d in self.frame()['devices']), 'peer absent')
        self.wait(lambda: len(children(self.agent.pid)) == 1, 'expected UI only')

    def shutdown(self):
        (self.profile/'stop').touch()
        assert self.agent.wait(timeout=12) == 0


def transfer(a, b, mode):
    prior = (b.frame().get('transfer') or {}).get('sid')
    source = a.root/('文档-'+mode)
    source.mkdir()
    (source/'空目录').mkdir()
    sample = source/'测试-🌙.bin'
    sample.write_bytes(os.urandom((66 if mode == "verify" else 6)*1024*1024+3))
    (source/'empty').touch()
    dest = b.root/('received-'+mode)
    dest.mkdir()
    if mode == 'collision':
        (dest/source.name).mkdir()
    initial = time.monotonic()
    a.send('send-file', peer=b.id, path=str(source), rate=(0 if mode ==
           "verify" else 2*1024*1024), forceRelay=mode == 'relay')
    offer = b.phase('offer', prior)
    assert not list(dest.rglob('*.bin')) and offer['name'] == source.name and offer['count'] == 4
    assert offer['total'] == sample.stat().st_size and offer['peer'] == a.id
    assert len(children(a.agent.pid)) == len(children(b.agent.pid)) == 2
    route = 'relay' if mode == 'relay' else 'host'
    assert offer['pair'] == route
    if mode == 'reject':
        b.send('decline-file', sid=offer['sid'], job=offer['job'])
        b.phase('declined', prior)
        a.wait(lambda: (a.frame().get('transfer') or {}).get('phase')
               == 'declined', 'sender did not release rejected task')
        b.ready(a)
        a.ready(b)
        assert not list(dest.iterdir())
        print('PASS declined authenticated file; no destination writes')
        return {'mode': mode, 'declined': True, 'writes': 0}
    b.send('accept-file', directory=str(dest), sid=offer['sid'], job='00000000-0000-4000-8000-000000000000')
    time.sleep(.75)
    assert b.frame()['transfer']['phase'] == 'offer' and not list(dest.rglob('*.bin'))
    b.send('accept-file', directory=str(dest), sid=offer['sid'], job=offer['job'])
    b.phase('receiving', prior)
    if mode == 'relay':
        (a.profile/'close-ui').touch()
        a.wait(lambda: len(children(a.agent.pid)) == 1, 'UI failed to close')
    completed = b.phase('complete', prior)
    if mode == 'relay':
        a.wait(lambda: len(children(a.agent.pid)) == 0, 'worker failed to exit')
        (a.profile/'open-ui').touch()
    outgoing = a.phase('complete', prior)
    assert completed['bytes'] == outgoing['bytes'] == sample.stat().st_size
    assert outgoing['pair'] == route
    final = dest/(source.name+(' (1)' if mode == 'collision' else ''))
    if mode == 'collision':
        assert not list((dest/source.name).iterdir())
    assert sha(sample) == sha(final/sample.name) and (final /
                                                      '空目录').is_dir() and not (final/'empty').stat().st_size
    assert not list(dest.glob('.ankidesk-*'))
    a.ready(b)
    b.ready(a)
    print('PASS signed agents, CPace, explicit approval, no-overwrite, SHA-256:', mode, route)
    return {'mode': mode, 'route': route, 'bytes': completed['bytes'], 'elapsed_s': round(time.monotonic()-initial, 2),
            'hash_equal': True, 'workers_reaped': True, 'closed_sender_ui': mode == 'relay'}


def pause_resume(a, b):
    previous = a.frame()['transfer']['sid']
    source = a.root/'resume.bin'
    source.write_bytes(os.urandom(8*1024*1024+187))
    dest = b.root/'resumed'
    dest.mkdir()
    a.send('send-file', peer=b.id, path=str(source), rate=1048576)
    offer = b.phase('offer', previous)
    b.send('accept-file', directory=str(dest), sid=offer['sid'], job=offer['job'])
    a.wait(lambda: (a.frame().get('transfer') or {}).get('bytes', 0) > 1024 *
           1024 and a.frame()['transfer']['phase'] == 'sending', 'no progress')
    a.send('pause-file', sid=offer['sid'])
    paused = a.phase('paused', previous)
    assert paused['job'] == offer['job']
    a.ready(b)
    b.ready(a)
    partial, = dest.glob('.ankidesk-*/0.part')
    saved = partial.stat().st_size
    assert 0 < saved < source.stat().st_size and not (dest/source.name).exists()
    (a.profile/'close-ui').touch()
    a.wait(lambda: not children(a.agent.pid), 'UI close failed')
    (a.profile/'open-ui').touch()
    a.ready(b)
    assert str(source).encode() not in (a.profile/'device.sealed').read_bytes()
    a.restart()
    a.ready(b)
    b.ready(a)
    assert a.frame()['transfer']['phase'] == 'paused' and a.frame()['transfer']['job'] == offer['job']
    assert len(children(a.agent.pid)) == 1
    a.send('resume-file', job=offer['job'])
    second = b.phase('offer', offer['sid'])
    assert second['job'] == offer['job'] and second['sid'] != offer['sid']
    assert saved == partial.stat().st_size
    b.send('accept-file', directory=str(dest), sid=second['sid'], job=second['job'])
    a.wait(lambda: a.frame()['transfer']['phase'] == 'sending' and a.frame()
           ['transfer'].get('bytes', 0) > 0, 'resume progress absent')
    assert a.frame()['transfer']['bytes'] >= saved
    b.phase('complete', offer['sid'])
    a.phase('complete', offer['sid'])
    assert sha(source) == sha(dest/source.name) and not list(dest.glob('.ankidesk-*'))
    print('PASS explicit pause, reopen, new session proof, reapproval and verified prefix', saved)
    return {'mode': 'pause-resume', 'offset': saved, 'bytes': source.stat().st_size, 'new_session': True, 'sender_agent_restarted': True, 'reapproved': True, 'hash_equal': True}


def resume_folder(a, b):
    previous = (b.frame().get('transfer') or {}).get('sid')
    source = a.root/'batch'
    nested = source/'nested'
    nested.mkdir(parents=True)
    (source/'empty').mkdir()
    (source/'a.bin').write_bytes(os.urandom(160089))
    (nested/'b.bin').write_bytes(os.urandom(6*1024*1024+7))
    dest = b.root/'batch-received'
    dest.mkdir()
    (dest/'batch').mkdir()
    extras = []
    for folder in ['one', 'two']:
        path = a.root/folder/'same.txt'
        path.parent.mkdir()
        path.write_text(folder)
        extras.append(str(path))
    a.send('send-file', peer=b.id, path=str(source), additional=extras, rate=1048576)
    offer = b.phase('offer', previous)
    assert offer['count'] == 7
    b.send('accept-file', directory=str(dest), sid=offer['sid'], job=offer['job'])
    a.wait(lambda: (a.frame().get('transfer') or {}).get('bytes', 0) > 1048576, 'folder progress absent')
    a.send('pause-file', sid=offer['sid'])
    a.phase('paused', previous)
    a.ready(b)
    b.ready(a)
    first = dest/'batch (1)'/'a.bin'
    assert sha(first) == sha(source/'a.bin')
    inode = first.stat().st_ino
    part, = dest.glob('.ankidesk-*/4.part')
    saved = part.stat().st_size
    assert 0 < saved < (nested/'b.bin').stat().st_size
    a.restart()
    b.restart()
    a.ready(b)
    b.ready(a)
    assert a.frame()['transfer']['job'] == offer['job']
    a.send('resume-file', job=offer['job'])
    new = b.phase('offer', offer['sid'])
    assert new['job'] == offer['job'] and new['sid'] != offer['sid'] and part.stat().st_size == saved
    b.send('accept-file', directory=str(dest), sid=new['sid'], job=new['job'])
    a.wait(lambda: a.frame()['transfer'].get('bytes', 0) >= saved+160089, 'missing folder resume progress')
    a.phase('complete', offer['sid'])
    b.phase('complete', offer['sid'])
    assert sorted(p.name for p in dest.iterdir()) == ['batch', 'batch (1)', 'same (1).txt', 'same.txt']
    assert (dest/'same.txt').read_text() == 'one' and (dest/'same (1).txt').read_text() == 'two'
    assert first.stat().st_ino == inode and (first.parent/'empty').is_dir()
    assert sha(first.parent/'nested/b.bin') == sha(nested/'b.bin') and sha(first) == sha(source/'a.bin')
    print('PASS resumed multi-selection and nested folder with collision, prior verified file unchanged, new grant, offset', saved)
    return dict(mode='folder-resume', selection_roots=3, identical_names=True, prior_entries=4, offset=saved, earlier_file_preserved=True, hash_equal=True, both_agents_restarted=True)


def main():
    os.umask(0o077)
    target = WORK/'runs'/dt.datetime.now().strftime('mac-signed-file-%Y%m%d-%H%M%S')
    target.mkdir()
    print(target)
    report = {'scope': 'two macOS Agents; separate native transfer workers; Qt IPC driver; private TLS/WSS API and TURN/UDP',
              'complete': False, 'sha256': {n: sha(BIN/n) for n in ['AnkiDeskAgent', 'AnkiDeskTransfer', 'ankideskd']}, 'results': []}
    with Lab(relay=True) as lab:
        a = Peer(lab, 'first')
        b = Peer(lab, 'second')
        try:
            a.ready(b)
            b.ready(a)
            for left, right, mode in [(a, b, 'reject'), (a, b, 'collision'), (b, a, 'relay'), (a, b, 'verify')]:
                report['results'].append(transfer(left, right, mode))
                (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')
            report['results'].append(pause_resume(a, b))
            report['results'].append(resume_folder(a, b))
            assert all(d['online'] for d in lab.devices()) and len(lab.devices()) == 2
            for p in (a, b):
                assert p.events().splitlines().count('file-authenticated') == 8
                assert p.events().splitlines().count('file-complete') == 5
                assert p.events().splitlines().count('file-verifying') == 1
                assert lab.password not in p.events()
            a.shutdown()
            b.shutdown()
        except Exception:
            for p in (a, b):
                print(p.root.name, [x for x in p.events().splitlines()
                      if x.startswith(('file-', 'ui-', 'pong', 'retrying'))][-16:])
                if (p.root/'frame').exists():
                    print('last phase:', (p.frame().get('transfer') or {}).get('phase'))
            raise
    report['complete'] = True
    (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
