"""Shared native process measurement helpers."""
import re
import statistics
import subprocess as sp


def mac_footprint(pid, expected_child=None):
    text = sp.check_output(['/usr/bin/footprint', '-f', 'bytes', '-p', str(pid)],
                           text=True, stderr=sp.DEVNULL, timeout=8)
    size = int(re.search(r'^\s*phys_footprint:\s*(\d+) B', text, re.M)[1])
    # Never report a partial total if the target starts a worker.
    p = sp.run(['/usr/bin/pgrep', '-P', str(pid)], capture_output=True, text=True)
    if p.returncode not in (0, 1) or p.stdout.split() != ([] if expected_child is None else [str(expected_child)]):
        raise RuntimeError('child process not included')
    return size


def summary(samples, elapsed, group, ready_ms, beats):
    mem = [s['bytes']/1048576 for s in samples]
    return dict(group=group, online_ms=ready_ms, elapsed_s=round(elapsed, 2), observed_heartbeat_updates=beats,
                median_mib=round(statistics.median(mem), 2), max_mib=round(max(mem), 2),
                net_mib=round(mem[-1]-mem[0], 2), samples=samples)
