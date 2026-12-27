"""Offline audit of two published images and the separate physical-machine rehearsal."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys
import tempfile
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'bench'))
from delivery import verify_windows, inventory
from installer import PREVIOUS, PREVIOUS_UNINSTALLER

CASES = '''install-base inventory-initial no-unconfirmed-switch foreign-document busy-image
external-hardlink directory-junction changed-payload replaced-uninstaller changed-manifest
inventory-refused fail-before-publish inventory-fail-before-publish fail-after-publish
inventory-fail-after-publish changed-stage interrupt inventory-interrupted no-implicit-recovery
recover inventory-restored confirm-upgrade inventory-upgraded changed-backup inventory-rollback-refused
confirm-rollback inventory-rolled-back upgrade-again inventory-upgraded-again remove-both-images
inventory-uninstalled older-backup-preserved'''.split()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(file):
    with file.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def check_report(report, archives, manifests, installers, uninstallers):
    cases = CASES
    if 'profile_switch' in report:
        require(report['profile_switch'] is True, 'invalid joint rehearsal marker')
        cases = CASES[:-3] + ['rollback-after-revocation', 'inventory-revoked-rollback',
                              'upgrade-signed-out', 'inventory-signed-out-upgrade'] + CASES[-3:]
    require(report['complete'] is True and report['checks'] == cases, 'incomplete or reordered test')
    require(report['archives'] == archives and report['manifests'] == manifests, 'different input images')
    fixture = report['installers'] + report['uninstallers']
    require(len(report['installers']) == len(report['uninstallers']) == 2 and len(set(fixture)) == 4 and
            all(re.fullmatch('[0-9a-f]{64}', x) for x in fixture) and set(fixture).isdisjoint(installers+uninstallers),
            'fixture and interactive executables must be separate')


def check(baseline, candidate, report):
    work = Path(os.environ['ANKIDESK_WORK_DIR'])
    seven = work/'deps/sevenzip/26.06_1/libexec/7zz'
    manifests, installers, uninstallers = [], [], []
    for archive in (baseline, candidate):
        verify_windows(archive)
        exe = archive.with_suffix('.exe')
        installers.append(digest(exe))
        with tempfile.TemporaryDirectory(dir=work/'tmp') as tmp, ZipFile(archive) as z:
            sp.run([seven, 'x', '-y', '-o'+tmp, exe], stdout=sp.DEVNULL, check=True)
            root = Path(tmp)
            members = {x.relative_to(root).as_posix() for x in root.rglob('*') if x.is_file()}
            payload = inventory(False) | {'manifest.json'}
            un = '$PLUGINSDIR/Uninstall.exe'
            expected = {un, '$PLUGINSDIR/modern-wizard.bmp', '$PLUGINSDIR/System.dll', '$PLUGINSDIR/nsDialogs.dll',
                        '$PLUGINSDIR/AnkiDeskSetupGuard.exe'}
            require(members == payload | expected, 'unexpected interactive installer contents')
            for name in payload:
                require((root/name).read_bytes() == z.read(name), 'mismatched installed file: '+name)
            uninstallers.append(digest(root/un))
            manifests.append(digest(root/'manifest.json'))
            if archive == baseline:
                require(manifests[0] == PREVIOUS and uninstallers[0] == PREVIOUS_UNINSTALLER,
                        'baseline is not the build-pinned previous preview')
                continue
            guard = (root/'$PLUGINSDIR/AnkiDeskSetupGuard.exe').read_bytes()
            require(manifests[0] != manifests[1] and all(token.encode('ascii') in guard for token in
                    [*manifests, uninstallers[0]]), 'missing old or new installation pin')
            for token in ('AdeskM0', '.installer-test', 'JNI_CreateJavaVM', 'jvm.dll', 'java.exe'):
                require(all(token.encode(encoding) not in guard for encoding in ['ascii', 'utf-16le']),
                        'invalid production guard contents: '+token)
    result = json.loads(report.read_text())
    check_report(result, [digest(baseline), digest(candidate)], manifests, installers, uninstallers)
    print('PASS both published installers, exact files, build-pinned manifests and previous uninstaller; '
          f"{len(result['checks'])} separate sandbox checks")


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('baseline', type=Path)
    ap.add_argument('candidate', type=Path)
    ap.add_argument('report', type=Path)
    args = ap.parse_args()
    check(args.baseline, args.candidate, args.report)
