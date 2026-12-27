"""Repeated authorized read-only WebRTC sessions, synthetic macOS source only."""
import datetime as dt
import json
import os
import time
import argparse
from desktop_check import phase, establish, decoded
from lab import Lab, WORK, BIN
from signed_file import Peer
from ui_check import children
from online import mac_footprint
from transfer_check import sha


def record(path, report):
    tmp = path/'report.tmp'
    tmp.write_text(json.dumps(report, indent=2)+'\n')
    tmp.replace(path/'report.json')


def idle(peer):
    ui, = children(peer.agent.pid)
    return mac_footprint(peer.agent.pid, ui)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rounds', type=int, default=100)
    parser.add_argument('--observe', type=int, choices=[0, 300, 1800], default=0)
    parser.add_argument('--input-fixture', action='store_true')
    args = parser.parse_args()
    assert 1 <= args.rounds <= 100
    os.umask(0o077)
    target = WORK/'runs'/dt.datetime.now().strftime('mac-view-cycles-%Y%m%d-%H%M%S')
    target.mkdir()
    print(target)
    report = dict(complete=False, scope='macOS same host, two signed native Agents with IPC fixtures; 1 initial + N fresh approved synthetic WebRTC sessions, no desktop capture or OS input',
                  requested=args.rounds, synthetic_inputs=args.input_fixture, observe_seconds=args.observe, sha256={n: sha(BIN/n) for n in ('ankideskd', 'AnkiDeskAgent', 'AnkiDeskHost', 'AnkiDeskViewer')}, rounds=[])
    with Lab(relay=True) as lab:
        a = Peer(lab, 'viewer', desktop=True, lifetime=4000)
        b = Peer(lab, 'host', desktop=True, lifetime=4000)
        a.ready(b)
        b.ready(a)
        seen = set()
        try:
            for i in range(1+args.rounds):
                before = time.monotonic()
                key, start = establish(a, b, False, probe=args.input_fixture)
                assert key['sid'] not in seen
                seen.add(key['sid'])
                count = decoded(a, start)
                assert count >= 15
                # Alternate local stop on the host and close by the viewer.
                if i % 2:
                    a.send('end-view', peer=b.id, sid=key['sid'])
                else:
                    b.send('end-view', **key)
                phase(a, 'ended')
                phase(b, 'ended')
                a.ready(b)
                b.ready(a)
                assert all(p.agent.poll() is None and p.events().splitlines().count('online') == 1 for p in (a, b))
                report['rounds'].append(dict(cycle=i, changed_frames_at_least=count, viewer_idle_agent=idle(
                    a), host_idle_agent=idle(b), elapsed_s=round(time.monotonic()-before, 3)))
                if not i % 10:
                    print('Established and released', i, 'reconnects plus initial session')
                record(target, report)
                # Remain under the ordinary signaling connection rate limit.
                time.sleep(max(1.05, 3.5-(time.monotonic()-before)))
            for peer in (a, b):
                assert peer.events().splitlines().count('view-verified') == 1+args.rounds
                (peer.profile/'close-ui').touch()
                peer.wait(lambda: not children(peer.agent.pid), 'orphaned worker')
            report['after_close'] = {'viewer_footprint': mac_footprint(
                a.agent.pid), 'host_footprint': mac_footprint(b.agent.pid)}
            if args.observe:
                from after_close import observe
                observe(lab, {'viewer': a, 'host': b}, args.observe, target, report, record)
            a.shutdown()
            b.shutdown()
            report['complete'] = True
        finally:
            record(target, report)
    print('PASS fresh SID and mutual proof, decoded changes and worker reaping on each session')


if __name__ == '__main__':
    main()
