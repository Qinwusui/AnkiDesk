"""Exercise a copied preview app, in a new home with no credentials or network login."""
import argparse
import hashlib
import json
import struct
import uuid
import os
from pathlib import Path
import shutil
import subprocess as sp
import tempfile
from lab import WORK, wait_until, stop
from ui_check import children
from packaged_login import login_frame
from mac_target import check_bundle


def check(app):
    check_bundle(app)
    with tempfile.TemporaryDirectory(dir=WORK/'tmp', prefix='preview-') as tmp:
        root = Path(tmp)
        copy = root/'AnkiDesk Community Preview.app'
        shutil.copytree(app, copy, symlinks=True)
        sp.run(['codesign', '--verify', '--deep', '--strict', copy], check=True)
        env = {'HOME': tmp, 'TMPDIR': tmp+'/', 'PATH': '/usr/bin:/bin', 'LANG': 'en_US.UTF-8'}
        exe = copy/'Contents/MacOS/AnkiDesk'
        assert sp.run([exe, '--lab-config', 'test.json'], env=env, cwd=root).returncode == 64
        assert sp.run([exe, '--login-item'], env=env, cwd=root).returncode == 64
        assert b'testLoginItem' not in exe.read_bytes()
        assert 'ServiceManagement.framework' in sp.check_output(['otool', '-L', exe], text=True)
        # Test the bundled local source inspector, not the lab worker. Compute
        # the protocol metadata independently; do not grant a transfer lease.
        sample = root/'source.bin'
        sample.write_bytes(b'local-only')
        os.utime(sample, (1700000000, 1700000000))
        request = str(uuid.uuid4())
        message = dict(op='inspect-source', request=request, path=str(sample), additional=[])
        result = sp.run([exe.parent/'AnkiDeskTransfer'], input=(json.dumps(message)+'\n').encode(), env=env,
                        cwd=root, capture_output=True, timeout=20, check=True)
        metadata = struct.pack('>BIH', 4, 0xffffffff, len(sample.name)) + sample.name.encode('ascii')
        metadata += struct.pack('>BQQ', 0, sample.stat().st_size, 1700000000000)
        expected = dict(op='source-manifest', request=request, manifest=hashlib.sha256(metadata).hexdigest())
        first = json.loads(result.stdout)
        binding = first.pop('sourceId')
        assert first == expected and len(binding) == 64 and bytes.fromhex(binding).hex() == binding
        original = sample.rename(root/'preserved.bin')
        sample.write_bytes(original.read_bytes())
        os.utime(sample, ns=(1700000000000000000, 1700000000000000000))
        check_again = sp.run([exe.parent/'AnkiDeskTransfer'], input=(json.dumps(message)+'\n').encode(), env=env,
                             cwd=root, capture_output=True, timeout=20, check=True)
        second = json.loads(check_again.stdout)
        assert second.pop('sourceId') != binding and second == expected
        print('PASS macOS packaged transfer worker: identical manifest, distinct local objects, no network session')
        log = root/'launch.log'
        with log.open('wb') as output:
            p = sp.Popen([exe], cwd=root, env=env, stdin=sp.DEVNULL, stdout=output, stderr=output)
        try:
            def first_frame():
                read = log.read_text(errors='replace')
                if p.poll() is not None or 'ui-closed' in read or 'ui-unavailable' in read:
                    raise RuntimeError('preview launch failed: '+read[-760:])
                return login_frame(read) is not None
            wait_until(first_frame, 'no login window', 10)
            child, = children(p.pid)
            assert not children(child)
            for pid in (p.pid, child):
                mapped = sp.check_output(['lsof', '-Fn', '-p', str(pid)], text=True)
                assert 'libjvm' not in mapped and str(WORK/'qt') not in mapped
                assert ('QtQuick.framework' in mapped) == (pid == child)
            assert not list(root.rglob('device.sealed'))
            print('PASS relocated macOS preview: login frame, bundled Qt, no JVM, no test config')
        finally:
            stop(p)


if __name__ == '__main__':
    os.umask(0o077)
    ap = argparse.ArgumentParser()
    ap.add_argument('app', type=Path)
    check(ap.parse_args().app)
