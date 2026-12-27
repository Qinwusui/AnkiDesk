"""Package a stand-alone, interactive offline switcher in the preview DMG."""
import argparse
import hashlib
import os
from pathlib import Path
import plistlib
import shutil
import stat
import subprocess as sp
import tempfile

from mac_signing import developer_team, sign, verify_bundle
from mac_target import MINIMUM, check_bundle
from preview_release import BUILD, MAC_BACKUP, MAC_BASE as PREVIOUS, PREDECESSOR, VERSION

APP = 'AnkiDesk Community Preview.app'
UTILITY = 'Upgrade AnkiDesk.app'


def fingerprint(app):
    records = []
    for path in sorted(app.rglob('*'), key=lambda p: p.relative_to(app).as_posix()):
        name = path.relative_to(app).as_posix().encode('ascii')
        info = path.lstat()
        if path.is_symlink():
            target = os.readlink(path)
            if os.path.isabs(target) or '..' in Path(target).parts or not path.resolve(strict=True).is_relative_to(app.resolve()):
                raise ValueError('unsafe framework link')
            kind, value = b'l', target.encode('ascii')
        elif stat.S_ISDIR(info.st_mode):
            kind, value = b'd', b''
        elif stat.S_ISREG(info.st_mode) and info.st_nlink == 1:
            kind = b'x' if info.st_mode & 0o111 else b'f'
            with path.open('rb') as src:
                value = hashlib.file_digest(src, 'sha256').hexdigest().encode('ascii')
        else:
            raise ValueError('unexpected object in application')
        records.append(kind + name + b'\0' + value + b'\0')
    return hashlib.sha256(b''.join(records)).hexdigest()


def build(app, destination, baseline=None, *, identity=None):
    if baseline is not None and identity is not None:
        raise ValueError('distribution signing is unavailable for a rehearsal binary')
    team = developer_team(identity) if identity is not None else None
    work = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    if (not destination.resolve().is_relative_to(work) or app.name != APP or destination.exists() or
            work.stat().st_dev == Path.home().stat().st_dev):
        raise ValueError('expected a new path in the external workspace')
    info = plistlib.loads((app/'Contents/Info.plist').read_bytes())
    if info['CFBundleIdentifier'] != 'io.github.ankidesk.native.preview' or info['CFBundleShortVersionString'] != VERSION:
        raise ValueError('not a native update candidate')
    if team:
        verify_bundle(app, team)
    else:
        sp.run(['codesign', '--verify', '--deep', '--strict', app], check=True)
        check_bundle(app)
    candidate = fingerprint(app)
    source = Path(__file__).resolve().parents[2]/'scripts/macos/upgrade.mm'
    testing = baseline is not None
    if testing and (not destination.resolve().is_relative_to(work/'tmp') or fingerprint(baseline) != PREVIOUS):
        raise ValueError('the rehearsal requires a verified previous image and a private output')
    if not testing and destination.name != UTILITY:
        raise ValueError('invalid utility name')
    with tempfile.TemporaryDirectory(dir=work/'tmp') as tmp:
        header = Path(tmp)/'upgrade_input.hpp'
        header.write_text(f'constexpr auto previousDigest = "{PREVIOUS}";\nconstexpr auto currentDigest = "{candidate}";\n'
                          f'constexpr auto backupName = "{MAC_BACKUP}";\n'
                          f'constexpr auto oldVersion = "{PREDECESSOR}";\nconstexpr auto newVersion = "{VERSION}";\n')
        binary = Path(tmp)/'AnkiDeskUpgrade'
        flags = ['-fsanitize=address,undefined'] if testing else ['-Os']
        sp.run(['clang++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-fobjc-arc', '-I'+tmp, *flags,
                '-arch','arm64','-mmacosx-version-min='+MINIMUM,'-Wl,-fatal_warnings',
                source.parents[1].parent/'native/tests/upgrade_mac.mm' if testing else source,
                '-framework', 'AppKit', '-framework', 'Security', '-o', binary], check=True)
        if testing:
            shutil.copy(binary, destination)
            return
        payload = binary.read_bytes()
        if any(tag in payload for tag in [b'upgrade-rehearsal', b'fault-after-swap', b'libjvm', b'JNI_CreateJavaVM', b'clang_rt.asan']):
            raise ValueError('unexpected code in upgrade assistant')
        if not all(value.encode('ascii') in payload for value in [candidate, PREVIOUS]):
            raise ValueError('missing pinned application fingerprint')
        c = destination/'Contents'
        (c/'MacOS').mkdir(parents=True)
        (c/'Resources').mkdir()
        shutil.copy(binary, c/'MacOS'/binary.name)
        shutil.copy(app/'Contents/Resources/AnkiDesk.icns', c/'Resources/AnkiDesk.icns')
        props = dict(CFBundleIdentifier='io.github.ankidesk.native.preview.upgrade', CFBundleName='Upgrade AnkiDesk',
                     CFBundleDisplayName='升级或还原 AnkiDesk', CFBundleIconFile='AnkiDesk.icns', CFBundleExecutable=binary.name,
                     CFBundlePackageType='APPL', CFBundleVersion=BUILD, CFBundleShortVersionString=VERSION, LSMinimumSystemVersion=MINIMUM)
        (c/'Info.plist').write_bytes(plistlib.dumps(props))
        sign(destination, identity)
        if team:
            verify_bundle(destination, team, helper=True)
        else:
            check_bundle(destination,helper=True)
            sp.run(['codesign', '--verify', '--deep', '--strict', destination], check=True)
        print('PASS offline assistant pinned', candidate, 'and', PREVIOUS)


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    cli.add_argument('app', type=Path)
    cli.add_argument('destination', type=Path)
    cli.add_argument('--sign-identity')
    args = cli.parse_args()
    build(args.app, args.destination, identity=args.sign_identity)
