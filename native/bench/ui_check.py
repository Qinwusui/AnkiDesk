"""On-demand management UI; real account, device list and signal, no screen capture."""
import argparse
import base64
import datetime as dt
import hashlib
import json
import os
import re
import secrets
import signal
import shutil
import statistics
import subprocess as sp
import time
from lab import Lab, WORK, BIN, wait_until, stop
from online import mac_footprint


def register(lab, name, platform):
    body = {'name': name, 'platform': platform,
            'public_key': base64.b64encode(secrets.token_bytes(32)).decode()}
    return lab.call('/v1/devices', body, token=lab.observer['access_token'])['id']


def children(pid):
    p = sp.run(['pgrep', '-P', str(pid)], capture_output=True, text=True)
    assert p.returncode in (0, 1)
    return [int(x) for x in p.stdout.split()]


def measure(lab, profile, mode, key, seconds, initial, *, runtime=BIN, lifecycle=None):
    cfg = lab.bootstrap() | {'frontend': mode, 'labSeconds': seconds+160, 'identityStore': 'test-fd'}
    if not initial:
        del cfg['password']
    path = profile/'test.json'
    path.write_text(json.dumps(cfg))
    log = profile/'events'
    with log.open('wb') as out:
        agent = sp.Popen([runtime/'AnkiDeskAgent', '--lab-config', path], cwd=profile, env=lab.env,
                         stdin=sp.PIPE, stdout=out, stderr=out)
        agent.stdin.write(key)
        agent.stdin.close()

    def mark(name):
        (profile/name).touch()

    def events():
        return log.read_text(errors='replace')

    def expect(pattern, start=0, timeout=25):
        def check():
            text = events()[start:]
            if 'ui-unavailable' in text or agent.poll() is not None:
                raise RuntimeError('premature exit: '+text[-850:])
            return re.search(pattern, text, re.M)
        return wait_until(check, 'missing event '+pattern, timeout)

    qt_times, launches, renderers = [], [], []

    def launch():
        i = len(events())
        mark('open-ui')
        child = int(expect(r'^ui-launched (\d+)$', i)[1])
        reply = expect(r'^ui-(frame|applied) (\d+) (\d+) (\d+)$', i)
        receipt, serial, ready, count = reply.groups()
        assert receipt == 'frame' and serial == '1' and count == '3', 'unexpected first UI reply'
        ready = int(ready)
        stages = list(map(int, expect(r'^qt-start (\d+) (\d+) (\d+) (\d+) (\d+)$', i).groups()))
        assert stages == sorted(stages) and stages[-1] <= ready+3
        if lifecycle:
            renderer = expect(r'^qt-runtime arm64 [0-9]+\.[0-9]+\.[0-9]+ (software|rhi)$', i)[1]
            renderers.append(renderer)
        qt_times.append(stages)
        launches.append(dict(pid=child, serial=int(serial), count=int(count), receipt=receipt))
        assert children(agent.pid) == [child]
        if lifecycle:
            lifecycle.opened(agent.pid,child)
        return child, ready

    def verify_online():
        assert agent.poll() is None
        assert not children(agent.pid)
        assert [d['id'] for d in lab.devices() if d['online']] == [did]
    try:
        expect('pong')
        assert initial or 'restored' in events()
        assert len(lab.devices()) == 3 and not children(agent.pid)
        did = next(d['id'] for d in lab.devices() if d['online'])
        before = mac_footprint(agent.pid)
        child, first = launch()
        print(mode, 'first UI frame', first, 'ms', flush=True)
        i = len(events())
        mark('open-ui')
        expect(r'^ui-frame \d+ \d+ 3$', i)
        assert children(agent.pid) == [child] and events().count('ui-launched') == 1
        i = len(events())
        extra = register(lab, 'Tablet · 临时设备', 'android')
        expect(r'^ui-frame \d+ \d+ 4$', i)
        i = len(events())
        lab.call('/v1/devices/'+extra, token=lab.observer['access_token'], method='DELETE')
        expect(r'^ui-frame \d+ \d+ 3$', i)
        time.sleep(3)
        samples = []
        start = time.monotonic()
        while time.monotonic()-start < seconds:
            assert children(agent.pid) == [child] and not children(child)
            front = mac_footprint(child)
            back = mac_footprint(agent.pid, expected_child=child)
            info = sp.check_output(
                ['ps', '-M', '-p', f'{agent.pid},{child}', '-o', 'pid='], text=True).strip().splitlines()
            samples.append(dict(s=round(time.monotonic()-start, 2), agent=back, ui=front, total=back+front,
                                threads=len(info)-1))
            time.sleep(1)
        i = len(events())
        closing=time.monotonic()
        mark('close-ui')
        expect('ui-closed', i)
        verify_online()
        after = mac_footprint(agent.pid)
        if lifecycle:
            lifecycle.closed(agent, did, events, closing)
        child, second = launch()
        i = len(events())
        assert children(agent.pid) == [child]
        os.kill(child, signal.SIGKILL)
        expect('ui-closed', i)
        verify_online()
        child, third = launch()
        verify_pid = child
        mark('stop')
        assert agent.wait(timeout=12) == 0
        assert sp.run(['ps', '-p', str(verify_pid)], stdout=sp.DEVNULL).returncode == 1
        wait_until(lambda: not any(d['online'] for d in lab.devices()), 'still online')
        vals = [x['total']/1048576 for x in samples]
        print(mode, 'PASS list update, singleton, close, crash, reopen, exit; total median MiB',
              round(statistics.median(vals), 2))
        return dict(mode=mode, launches=launches, renderers=renderers, restored=not initial, offline_after_exit=True,
                    first_frame_ms=[first, second, third], qt_ms=qt_times, startup_ok=max(first, second, third) <= 1000,
                    samples=samples, before=before, after=after,
                    total_median_mib=round(statistics.median(vals), 2), total_max_mib=round(max(vals), 2),
                    pongs=events().splitlines().count('pong'))
    except Exception:
        print(events()[-1200:].replace(lab.email, '[email]').replace(lab.password, '[password]'))
        raise
    finally:
        stop(agent)
        (profile/'stop').unlink(missing_ok=True)


def main():
    if not __debug__:
        raise RuntimeError('acceptance requires assertions')
    p = argparse.ArgumentParser()
    p.add_argument('--seconds', type=int, default=16)
    p.add_argument('--rounds', type=int, choices=range(1, 6), default=1)
    p.add_argument('--relocate', action='store_true', help='new private runtime for every round')
    args = p.parse_args()
    os.umask(0o077)
    assert 1 <= args.seconds <= 28800
    target = WORK/'runs'/dt.datetime.now().strftime('mac-ui-%Y%m%d-%H%M%S')
    target.mkdir()
    print(target)
    report = {'complete': False, 'rounds': args.rounds, 'relocate': args.relocate, 'seconds': args.seconds,
              'case': 'signed-in management list, 3 devices, no grants', 'metric': 'sum of phys_footprint bytes',
              'sha256': {f: hashlib.sha256((BIN/f).read_bytes()).hexdigest() for f in ('AnkiDeskAgent', 'AnkiDeskQt', 'AnkiDeskTransfer', 'AnkiDeskHost', 'AnkiDeskViewer')}, 'results': []}
    with Lab() as lab:
        for name, platform in [('Android · 测试平板', 'android'), ('Windows · 测试电脑', 'windows')]:
            did = register(lab, name, platform)
            lab.call('/v1/devices/'+did+'/offline', {}, lab.observer['access_token'])
        profile = lab.path/'ui'
        profile.mkdir(mode=0o700)
        for sub in ('home', 'tmp'):
            (profile/sub).mkdir(mode=0o700)
        key = secrets.token_bytes(32)
        (profile/'ca.pem').write_bytes(lab.ca.read_bytes())
        for i in range(args.rounds):
            runtime = BIN
            if args.relocate:
                # The same key and restored profile, but never reuse a Qt binary path.
                # Do not run or read the copied executables before the measured launch.
                runtime = lab.path/('runtime-'+str(i))
                runtime.mkdir(mode=0o700)
                for name in report['sha256']:
                    shutil.copy2(BIN/name, runtime/name)
                (runtime/'qt.conf').write_text('[Paths]\nPrefix='+str(WORK/'qt/mac_x64')+'\n')
            row = measure(lab, profile, 'qt', key, args.seconds, i == 0, runtime=runtime)
            for name, sha in report['sha256'].items():
                if hashlib.sha256((runtime/name).read_bytes()).hexdigest() != sha:
                    raise ValueError('changed UI test image')
            report['results'].append(row)
            (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    report['complete'] = True
    (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
