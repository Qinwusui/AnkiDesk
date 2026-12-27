"""Check the selected ICE route and independently hash received files."""
import argparse
import datetime as dt
import json
import os
from pathlib import Path
import subprocess as sp
import tempfile
import time
from lab import BIN, WORK
from transfer_check import sha


def run(mode):
    with tempfile.TemporaryDirectory(dir=WORK/'tmp', prefix='transfer-lab-') as path:
        root = Path(path)
        dst = root/'received'
        dst.mkdir()
        source = root/'payload'
        source.write_bytes(os.urandom(4*1024*1024+19))
        (root/'empty').touch()
        (root/'approved').write_bytes(sp.check_output([BIN/'FileFixture', 'manifest'], cwd=root))
        folder = dst/'Lab'
        folder.mkdir()
        offset = 256*1024+7
        with source.open('rb') as f:
            (dst/'.ankidesk-abc123-1.partial').write_bytes(f.read(offset))
        (root/'fixture.receipt').touch()
        start = time.monotonic()
        result = sp.run([BIN/'FileChannel', mode], cwd=root,
                        stdout=sp.PIPE, text=True, timeout=75, check=True)
        elapsed = time.monotonic()-start
        kind = 'relay' if mode == 'relay' else 'host'
        assert f'verified {kind} candidate pair' in result.stdout
        assert sha(folder/'数据-🌙.bin') == sha(source)
        assert (folder/'empty').stat().st_size == 0 and not list(dst.glob('*.partial'))
        print('PASS', mode, result.stdout.strip(), round(elapsed, 3), 's')
        return {'route': mode, 'selected_pair': [kind, kind], 'data_only': True, 'bytes': source.stat().st_size,
                'resume_offset': offset, 'verified_sha256': True, 'elapsed_s': round(elapsed, 3)}


if __name__ == '__main__':
    os.umask(0o077)
    p = argparse.ArgumentParser()
    p.add_argument('routes', nargs='+', choices=['relay', 'direct'])
    args = p.parse_args()
    target = WORK/'runs'/dt.datetime.now().strftime('mac-file-ice-%Y%m%d-%H%M%S')
    target.mkdir()
    print(target)
    report = {'complete': False, 'scope': 'two native peers on one host, isolated RTC data channel; no production grants',
              'sha256': sha(BIN/'FileChannel'), 'results': []}
    for route in args.routes:
        report['results'].append(run(route))
        (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    report['complete'] = True
    (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')
