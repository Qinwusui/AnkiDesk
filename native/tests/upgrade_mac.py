"""Rehearse with a published prior app and a newly packaged preview, never the user's app."""
import argparse
import os
import plistlib
import shutil
from pathlib import Path
import subprocess as sp
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from mac_upgrade import APP, UTILITY, build, fingerprint


def check(previous, candidate, *, observe=None):
    w = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    ids = [fingerprint(p) for p in (previous, candidate)]
    with tempfile.TemporaryDirectory(dir=w/'tmp') as tmp:
        binary = Path(tmp)/'rehearsal'
        build(candidate, binary, previous)
        env = dict(os.environ, TMPDIR=str(w/'tmp')+'/', HOME=tmp, UBSAN_OPTIONS='halt_on_error=1')
        if observe is None:
            sp.run([binary, previous, candidate], check=True, timeout=100, env=env)
        else:
            observe([binary, previous, candidate, '--profile-checkpoints'], env)
    if ids != [fingerprint(p) for p in (previous, candidate)]:
        raise RuntimeError('source changed during upgrade rehearsal')
    print('PASS source bundles unchanged:', *ids)


def mounted(previous, image, *, observe=None):
    w = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    sp.run(['hdiutil', 'verify', '-quiet', image], check=True)
    mount = sp.check_output(['hdiutil', 'attach', '-readonly', '-nobrowse', '-plist', image])
    root, = [Path(entry['mount-point']) for entry in plistlib.loads(mount)['system-entities'] if 'mount-point' in entry]
    try:
        tool = root/UTILITY/'Contents/MacOS/AnkiDeskUpgrade'
        if os.readlink(root/'Applications') != '/Applications' or not (os.statvfs(root).f_flag & os.ST_RDONLY):
            raise RuntimeError('not a read-only installation disk')
        sp.run(['codesign', '--verify', '--deep', '--strict', root/UTILITY], check=True)
        sp.run([tool, '--verify-payload'], check=True, timeout=20)
        if sp.run([tool, '--install'], timeout=10).returncode != 64:
            raise RuntimeError('unexpected noninteractive entry')
        with tempfile.TemporaryDirectory(dir=w/'tmp') as tmp:
            temp = Path(tmp)
            shutil.copytree(root/UTILITY, temp/UTILITY, symlinks=True)
            shutil.copytree(root/APP, temp/APP, symlinks=True)
            (temp/APP/'unexpected').write_bytes(b'not part of the app')
            if sp.run([temp/tool.relative_to(root), '--verify-payload'], timeout=20).returncode != 1:
                raise RuntimeError('changed sibling not refused')
        print('PASS read-only disk, signed helper, normal payload, no silent install and refused alteration')
        check(previous, root/APP, observe=observe)
    finally:
        sp.run(['hdiutil', 'detach', '-quiet', root], check=True)


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('previous', type=Path)
    ap.add_argument('candidate', type=Path)
    args = ap.parse_args()
    (mounted if args.candidate.suffix == '.dmg' else check)(args.previous, args.candidate)
