#!/usr/bin/python3
"""Lab-only UI driver. A sibling Agent still owns TLS, signal and worker IPC."""
import json
import os
from pathlib import Path
import select
import sys

folder = Path(__file__).resolve().parent
if not (folder/'fixture-only').is_file():
    raise SystemExit(64)
while True:
    if select.select([sys.stdin], [], [], .03)[0]:
        line = sys.stdin.buffer.readline()
        if not line:
            break
        frame = json.loads(line)
        assert frame['lab'] and frame['origin'].startswith(('https://127.0.0.1:', 'https://192.0.2.'))
        assert 'token' not in line.decode().lower() and 'credential' not in line.decode().lower()
        assert not any(x in frame for x in ('password', 'key', 'secret', 'path'))
        temp = folder/'out.tmp'
        temp.write_text(json.dumps(frame))
        temp.replace(folder/'frame')
        print(json.dumps(dict(v=1, op='frame',
              serial=frame['serial'], count=len(frame['devices']))), flush=True)
    cmd = folder/'command'
    if cmd.exists():
        raw = cmd.read_bytes()
        cmd.unlink()
        sys.stdout.buffer.write(raw+b'\n')
        sys.stdout.buffer.flush()
