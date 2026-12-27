"""Native sender against the native receiver over framed anonymous pipes."""
import argparse
import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import tempfile
import time
from lab import BIN, WORK, stop
from online import mac_footprint


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def exercise(root, size, mode):
    sender = BIN/'FileFixture'
    dst = root/'received'
    dst.mkdir()
    (root/'empty').touch()
    data = root/'payload'
    with data.open('wb') as f:
        f.write(os.urandom(65536))
        f.truncate(size)
        f.seek(size-65536)
        f.write(os.urandom(65536))
    # Bind the test to this exact manifest; no authorizations survive the fixture.
    (root/'approved').write_bytes(sp.check_output([sender, 'manifest'], cwd=root))
    offset = 0
    if mode in ('resume', 'tamper', 'large'):
        offset = 1024*1024+11
        with data.open('rb') as f:
            prior = f.read(offset)
        if mode == 'tamper':
            prior = b'X' + prior[1:] if prior[0] != 88 else b'Y'+prior[1:]
        (dst/'Lab').mkdir()
        folder = str(dst/'Lab').encode('ascii')
        (root/'fixture.receipt').write_bytes(b'\x01'+len(folder).to_bytes(2, 'big')+folder)
        (dst/'.ankidesk-abc123-1.partial').write_bytes(prior)
    if mode == 'collision':
        (dst/'Lab').mkdir()
    cmd = [sender, 'receive']
    begin = time.monotonic()
    with (root/'log').open('wb') as log:
        rx = sp.Popen(cmd, cwd=root, stdout=sp.PIPE, stdin=sp.PIPE, stderr=log)
        try:
            tx = sp.Popen([sender]+(['limit'] if mode == 'limit' else []),
                          cwd=root, stdout=rx.stdin, stdin=rx.stdout, stderr=log)
            rx.stdin.close()
            rx.stdout.close()
            samples = []
            try:
                while tx.poll() is None:
                    if time.monotonic()-begin > max(30, size/1048576/8):
                        raise RuntimeError('transfer timed out')
                    if mode == 'large':
                        try:
                            samples.append({'s': round(
                                time.monotonic()-begin, 2), 'native_sender': mac_footprint(tx.pid), 'native_receiver': mac_footprint(rx.pid)})
                        except (sp.CalledProcessError, TypeError):
                            if tx.poll() is None and rx.poll() is None:
                                raise
                    time.sleep(.5 if mode == 'large' else .04)
                rx.wait(timeout=15)
            finally:
                stop(tx)
        finally:
            stop(rx)
    seconds = time.monotonic()-begin
    result = {'case': mode, 'size': size, 'prefix_bytes': offset,
              'seconds': round(seconds, 3), 'samples': samples}
    if mode == 'tamper':
        assert tx.returncode == 3 and rx.returncode != 0 and b'resume prefix mismatch' in (
            root/'log').read_bytes()
        assert not any((dst/'Lab').iterdir())
        assert (dst/'.ankidesk-abc123-1.partial').read_bytes() == prior
    else:
        if tx.returncode or rx.returncode:
            raise RuntimeError((root/'log').read_text()[:750])
        folder = dst/('Lab (1)' if mode == 'collision' else 'Lab')
        if mode == 'collision':
            assert not any((dst/'Lab').iterdir())
        assert (folder/'empty').stat().st_size == 0 and not list(dst.glob('*.partial'))
        assert (folder/'数据-🌙.bin').stat().st_size == size
        assert sha(folder/'数据-🌙.bin') == sha(data)
        if mode == 'limit':
            assert seconds >= size/(4*1024*1024)-.04
        if samples:
            result['native_peak_mib'] = round(
                max(s['native_sender']+s['native_receiver'] for s in samples)/1048576, 2)
    print('PASS', mode, 'bytes', size, 'elapsed', round(seconds, 2),
          'native MiB', result.get('native_peak_mib', 'not measured'))
    return result


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    parser.add_argument('--large', action='store_true')
    args = parser.parse_args()
    target = WORK/'runs'/dt.datetime.now().strftime('mac-file-%Y%m%d-%H%M%S')
    target.mkdir()
    report = {'complete': False, 'scope': 'framed pipe, native C++ sender to native C++ receiver, no network',
              'sha256': {n: sha(BIN/n) for n in ('FileFixture',)}, 'cases': []}
    for mode in (['large'] if args.large else ['collision', 'resume', 'tamper', 'limit']):
        size = 10*1024**3 if args.large else 8*1024**2+31
        assert shutil.disk_usage(WORK).free > size*2+3*1024**3
        with tempfile.TemporaryDirectory(dir=WORK/'tmp', prefix='transfer-lab-') as path:
            report['cases'].append(exercise(Path(path).resolve(), size, mode))
    report['complete'] = True
    (target/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    print(target)


if __name__ == '__main__':
    main()
