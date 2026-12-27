"""Observe both signed Agent processes after all UI and media workers exit."""
import subprocess as sp
import time
from online import mac_footprint


def cpu(process):
    raw = sp.check_output(['ps', '-p', str(process.pid), '-o', 'time='], text=True).strip()
    value = 0.
    for part in raw.split(':'):
        value = value*60+float(part)
    return value


def observe(lab, peers, seconds, path, result, save):
    assert seconds in (300, 1800)
    snapshots = {name: dict(initial_cpu=cpu(peer.agent), start_pong=peer.events().splitlines().count(
        'pong'), max_bytes=0, stable_peak=0) for name, peer in peers.items()}
    result['after_close'] = snapshots
    start = time.monotonic()
    last = start
    index = 0
    with (path/'after-close.jsonl').open('w', buffering=1) as stream:
        import json
        while True:
            now = time.monotonic()
            elapsed = now-start
            if now-last > 14:
                raise RuntimeError('sample gap, observation incomplete')
            last = now
            if (path/'cancel').exists():
                raise InterruptedError('observation cancelled')
            online = {x['id'] for x in lab.devices() if x['online']}
            row = {'elapsed': round(elapsed, 3)}
            for name, peer in peers.items():
                stats = snapshots[name]
                events = peer.events().splitlines()
                assert peer.agent.poll() is None and peer.id in online and events.count('online') == 1
                assert 'retrying' not in events and 'reauth-required' not in events
                mem = mac_footprint(peer.agent.pid)
                pongs = events.count('pong')-stats['start_pong']
                row[name] = dict(bytes=mem, pongs=pongs)
                stats['max_bytes'] = max(stats['max_bytes'], mem)
                if elapsed >= 30:
                    stats['within_30s_peak'] = max(stats.get('within_30s_peak', 0), mem)
                if elapsed >= 300:
                    stats['stable_peak'] = max(stats['stable_peak'], mem)
                for mark in [30, 300, 1800]:
                    if elapsed <= mark:
                        stats[str(mark)+'s'] = row[name] | {'sample_at': round(elapsed, 3)}
                stats.update(elapsed_s=round(elapsed, 3), pongs=pongs, one_core_pct=round(
                    (cpu(peer.agent)-stats['initial_cpu'])*100/max(elapsed, 1), 4))
            stream.write(json.dumps(row)+'\n')
            if not index % 12 or elapsed >= seconds:
                save(path, result)
            if elapsed >= seconds:
                break
            index += 1
            time.sleep(min(4., seconds-elapsed))
    for stats in snapshots.values():
        assert stats['pongs'] >= seconds//17
        stats['memory_gate'] = stats['30s']['bytes'] <= 50*2**20 and stats['within_30s_peak'] <= 50 * \
            2**20 and stats['300s']['bytes'] <= 40*2**20 and stats['stable_peak'] <= 40*2**20
        stats['cpu_gate'] = stats['one_core_pct'] < .5
    print('Observed post-session footprint and uninterrupted signed presence:', seconds, 'seconds')
