"""An actual desktop agent against disposable PostgreSQL, Redis and TLS/WSS."""
import os
import json
import contextlib
import time
import secrets
import subprocess as sp
from lab import Lab, WORK, BIN, wait_until, stop
from online import mac_footprint, summary
import argparse
import datetime as dt
import hashlib
import platform
import signal


def spawn(lab, stack, seconds, bad_ca=False, bad_password=False):
    run = lab.path/('agent-'+secrets.token_hex(5))
    run.mkdir()
    (run/'ca.pem').write_bytes(b'invalid CA' if bad_ca else lab.ca.read_bytes())
    cfg = lab.bootstrap()
    cfg['labSeconds'] = seconds+120
    if bad_password:
        cfg['password'] = 'm0-test-invalid'
    (run/'test.json').write_text(json.dumps(cfg))
    log = run/'events'
    out = stack.enter_context(log.open('wb'))
    start = time.monotonic()
    p = sp.Popen([BIN/'AnkiDeskAgent', '--lab-config', run/'test.json'],
                 stdin=sp.DEVNULL, cwd=run, env=lab.env, stdout=out, stderr=sp.STDOUT)
    stack.callback(stop, p)
    return run, log, p, start


def measure(lab, seconds, warmup, output):
    existing = {d['id'] for d in lab.devices()}
    with contextlib.ExitStack() as stack:
        run, log, p, start = spawn(lab, stack, seconds+warmup)

        def ready():
            if p.poll() is not None:
                raise RuntimeError('native agent startup: '+log.read_text()[:180])
            if not (run/'online').exists() or 'pong' not in log.read_text():
                return False
            return next((x for x in lab.devices() if x['id'] not in existing and x['online']), None)
        device = wait_until(ready, 'missing signed WebSocket login or pong', 15)
        ready_ms = round((time.monotonic()-start)*1000)
        last = device['last_seen_at']
        did = device['id']
        print('Agent: signed WebSocket acknowledged, first pong in', ready_ms, 'ms', flush=True)
        time.sleep(warmup)
        samples = []
        begin = time.monotonic()
        beats = 0

        def cpu():
            raw = sp.check_output(['ps', '-p', str(p.pid), '-o', 'time='], text=True).strip()
            total = 0
            for segment in raw.split(':'):
                total = 60*total+float(segment)
            return total
        initial = cpu()
        peak = 0
        last_beat = begin
        max_gap = 0
        previous_sample = begin
        progress = output/'samples.jsonl'
        next_sample = begin
        before = log.read_text().splitlines().count('pong')
        while time.monotonic()-begin < seconds:
            if p.poll() is not None:
                raise RuntimeError('early agent exit')
            now = time.monotonic()
            if now < next_sample:
                time.sleep(min(next_sample-now, .3))
                continue
            samples.append({'second': round(now-begin, 3), 'bytes': mac_footprint(p.pid)})
            peak = max(peak, samples[-1]['bytes'])
            max_gap = max(max_gap, now - previous_sample)
            previous_sample = now
            if now - last_beat > 45 or max_gap > 12:
                raise RuntimeError('heartbeat or measurement gap; do not count catch-up samples')
            next_sample += 2
            if len(samples) % 3 == 1:
                d = next(d for d in lab.devices() if d['id'] == did)
                if not d['online']:
                    raise RuntimeError('went offline')
                if last != d['last_seen_at']:
                    last = d['last_seen_at']
                    last_beat = time.monotonic()
                    beats += 1
            if len(samples) == 1 or len(samples) % 15 == 0:
                snapshot = summary(samples[-150:], now-begin, 'agent', ready_ms, beats)
                snapshot.pop('samples')
                snapshot.update(count=len(samples), pid=p.pid, first_bytes=samples[0]['bytes'],
                                current_bytes=samples[-1]['bytes'], peak_mib=round(peak/1048576,3),
                                max_gap_s=round(max_gap,3), refreshes=log.read_text().splitlines().count('refreshed'),
                                cpu_pct_one_core=round((cpu()-initial)*100/max(1, now-begin), 4))
                with progress.open('a') as f:
                    f.write(json.dumps(snapshot)+'\n')
                tmp = output/'live.tmp'
                tmp.write_text(json.dumps(snapshot, indent=2)+'\n')
                tmp.replace(output/'live.json')
                print('agent', len(samples), 'samples', beats, 'heartbeat updates', flush=True)
            if (output/'cancel').exists():
                raise InterruptedError('Stopped by user')
        usage = cpu()-initial
        elapsed = time.monotonic()-begin
        events = log.read_text().splitlines()
        pongs = events.count('pong')-before
        (run/'stop').touch()
        p.wait(timeout=15)
        if p.returncode or not (run/'finished').is_file() or beats < max(1, seconds//20) or pongs < seconds//16 or 'retrying' in events:
            raise RuntimeError('incomplete agent cycle')
        wait_until(lambda: not any(d['online'] for d in lab.devices()
                   if d['id'] == did), 'device did not go offline')
        result = summary(samples, elapsed, 'agent', ready_ms, beats)
        result.update(max_gap_s=round(max_gap, 3), cpu_pct_one_core=round(usage * 100 / elapsed, 4),
                      pongs=pongs, refreshes=events.count('refreshed'), offline_after_exit=True)
        print({k: v for k, v in result.items() if k != 'samples'}, flush=True)
        return result


def faults(lab):
    for fault in ('bad_ca', 'bad_password'):
        with contextlib.ExitStack() as stack:
            run, log, p, start = spawn(lab, stack, 10, **{fault: True})
            rc = p.wait(timeout=16)
            if rc != (5 if fault == 'bad_ca' else 3) or (run/'online').exists():
                raise RuntimeError(fault+' not rejected')
        print('Rejected:', fault, flush=True)
    with contextlib.ExitStack() as stack:
        existing = {x['id'] for x in lab.devices()}
        run, log, p, start = spawn(lab, stack, 65)
        def event_count(s): return log.read_text().splitlines().count(s)
        wait_until(lambda: event_count('pong') > 0, 'initial pong')
        did = next(x['id'] for x in lab.devices() if x['id'] not in existing and x['online'])
        lab.devices()  # Refresh the observer's token if needed.
        proof = {'origin': lab.url, 'target': did, 'token': lab.observer['access_token']}
        sp.run([BIN/'invites'], cwd=lab.path, env=lab.env, input=json.dumps(proof).encode(),
               timeout=18, check=True)
        if event_count('remote-declined') != 1 or event_count('file-declined') != 1:
            raise RuntimeError('missing Agent rejection evidence')
        stop(lab.edge)
        wait_until(lambda: event_count('retrying') > 0, 'no reconnect after TLS proxy loss')
        lab.start_edge()
        wait_until(lambda: event_count('online') == 2 and event_count('pong') >= 2, 'reconnect', 30)
        if not any(x['id'] == did and x['online'] for x in lab.devices()):
            raise RuntimeError('registration changed')
        print('TLS endpoint restart: same process and device recovered', flush=True)
        lab.call('/v1/devices/'+did, token=lab.observer['access_token'], method='DELETE')
        if p.wait(12) != 3 or event_count('denied') != 1:
            raise RuntimeError('revocation not terminal')
        assert not any(x['id'] == did for x in lab.devices())
        print('Revocation: exit, no re-enrollment', flush=True)


if __name__ == '__main__':
    def terminate(*_):
        raise InterruptedError('measurement interrupted')
    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGHUP, terminate)
    ap = argparse.ArgumentParser()
    ap.add_argument('--seconds', type=int, default=65)
    ap.add_argument('--warmup', type=int, default=15)
    ap.add_argument('--rounds', type=int, default=2)
    ap.add_argument('--faults', action='store_true')
    opt = ap.parse_args()
    if not (32 <= opt.seconds <= 28800 and 2 <= opt.warmup <= 300 and 1 <= opt.rounds <= 5):
        ap.error('Invalid runtime or sample count')
    if opt.rounds * (opt.seconds + opt.warmup) > 29100:
        ap.error('Limit lab service runs to eight hours plus warm-up')
    os.umask(0o077)
    out = WORK/'runs'/dt.datetime.now().strftime('mac-agent-%Y%m%d-%H%M%S')
    out.mkdir()
    meta = {'suite': 'M1 temporary identity + native tray, no Host worker', 'os': platform.platform(), 'metric': 'phys_footprint',
            'binary_sha256': hashlib.sha256((BIN/'AnkiDeskAgent').read_bytes()).hexdigest(), 'parameters': vars(opt), 'complete': False, 'results': []}
    def save():
        tmp = out/'report.tmp'
        tmp.write_text(json.dumps(meta, indent=2)+'\n')
        tmp.replace(out/'report.json')

    save()
    print('Evidence:', out, flush=True)
    try:
        with Lab() as lab:
            for _ in range(opt.rounds):
                meta['results'].append(measure(lab, opt.seconds, opt.warmup, out))
                save()
            if opt.faults:
                faults(lab)
                meta['faults_passed'] = ['bad_ca', 'bad_password', 'remote_rejected',
                                         'transfer_rejected', 'edge_restart', 'device_revocation']
    except BaseException as exc:
        meta['failure'] = type(exc).__name__
        save()
        raise
    meta['complete'] = True
    save()
    print(out)
