"""Assemble an unpublished macOS + Windows native desktop delivery from one snapshot."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import runpy
import shutil
import stat
import subprocess
import tempfile

from mac_signing import XCRUN, developer_team, validate_ticket, verify_bundle, verify_signature

ROOT = Path(__file__).resolve().parents[2]
SCOPES = ('native', 'scripts/macos', 'scripts/windows')
MAC = 'AnkiDesk-Community-Preview-macos-arm64'
WIN = 'AnkiDesk-Community-Preview-windows-x64'
EXPECTED = {'macos': (MAC+'.zip', MAC+'.dmg'), 'windows': (WIN+'.zip', WIN+'.exe')}
RENAME_EXCL = 0x4


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def git(root, *args):
    return subprocess.check_output(['git', '--no-optional-locks', *args], cwd=root)


def sources(root):
    names = sorted(set(git(root, 'ls-files', '--cached', '--others', '--exclude-standard', '-z', '--', *SCOPES).split(b'\0')) - {b''})
    inventory = {}
    for name in names:
        path = Path(os.fsdecode(name))
        if path.is_absolute() or '..' in path.parts:
            raise ValueError('unexpected source path')
        src = root/path
        if src.resolve() != src:
            raise ValueError(f'symbolic link in build source: {path}')
        if not src.exists():  # A tracked deletion is represented by its absence.
            continue
        mode = src.stat().st_mode
        if not stat.S_ISREG(mode):
            raise ValueError(f'not a regular build input: {path}')
        inventory[path.as_posix()] = {'sha256': sha(src), 'execute_bits': mode & 0o111}
    if not {'scripts/macos/package.sh', 'scripts/windows/package.sh', 'native/bench/preview_release.py'} <= inventory.keys():
        raise ValueError('incomplete desktop source tree')
    return inventory


def freeze_source(root, snapshot):
    head = git(root, 'rev-parse', 'HEAD').decode('ascii').strip()
    inventory = sources(root)
    for name, expected in inventory.items():
        dest = snapshot/name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root/name, dest)
        dest.chmod(0o600 | expected['execute_bits'])
        if sha(dest) != expected['sha256']:
            raise ValueError(f'source changed while copying: {name}')
    if inventory != sources(root) or head != git(root, 'rev-parse', 'HEAD').decode('ascii').strip():
        raise ValueError('source changed while taking the build snapshot')
    return head, inventory


def environments(mode, root, inherited):
    env = {key: val for key, val in inherited.items()
           if key not in {'JAVA_HOME', 'PYTHONPATH', 'ANKIDESK_WINDOWS_SIGNER'}}
    env['PYTHONDONTWRITEBYTECODE'] = '1'
    if mode == 'preview':
        for key in ('ANKIDESK_MAC_SIGN_IDENTITY', 'ANKIDESK_MAC_NOTARY_PROFILE'):
            env.pop(key, None)
        return env, None
    required = ('ANKIDESK_MAC_SIGN_IDENTITY', 'ANKIDESK_MAC_NOTARY_PROFILE', 'ANKIDESK_SIGNTOOL_HOST',
                'ANKIDESK_SIGNTOOL_PATH', 'ANKIDESK_SIGNTOOL_THUMBPRINT', 'ANKIDESK_SIGNTOOL_TIMESTAMP_URL')
    missing = [key for key in required if not env.get(key, '').strip()]
    if missing:
        raise ValueError('signed candidate requires: '+', '.join(missing))
    team = developer_team(env['ANKIDESK_MAC_SIGN_IDENTITY'])
    # Read-only credential check; do not print account/team submission history.
    subprocess.run([XCRUN, 'notarytool', 'history', '--keychain-profile', env['ANKIDESK_MAC_NOTARY_PROFILE'],
                    '--output-format', 'json'], check=True, timeout=55, stdout=subprocess.DEVNULL)
    signer = root/'scripts/windows/sign-with-signtool.py'
    # Allow only our SignTool adapter in combined signed mode, not a test signer.
    subprocess.run([signer, 'preflight'], check=True, timeout=45, env=env)
    return env, team


def checksums(folder, names):
    sums = folder/'SHA256SUMS'
    if not sums.is_file() or sums.is_symlink():
        raise ValueError(f'missing checksum inventory in {folder.name}')
    values = {}
    for line in sums.read_text(encoding='ascii').splitlines():
        match = re.fullmatch(r'([a-f0-9]{64})  ([A-Za-z0-9.-]+)', line)
        if not match or match[2] not in names or match[2] in values:
            raise ValueError(f'invalid checksum inventory in {folder.name}')
        values[match[2]] = match[1]
    if set(values) != set(names):
        raise ValueError(f'incomplete artifact set in {folder.name}')
    for name, digest in values.items():
        path = folder/name
        if path.is_symlink() or not path.is_file() or sha(path) != digest:
            raise ValueError(f'artifact checksum mismatch: {path.name}')
    return values


def publish(source, target):
    rename = ctypes.CDLL(None, use_errno=True).renamex_np
    rename.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint)
    rename.restype = ctypes.c_int
    if rename(os.fsencode(source), os.fsencode(target), RENAME_EXCL):
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error), target)


def build(args):
    if platform.system() != 'Darwin' or platform.machine() != 'arm64':
        raise ValueError('combined desktop builds require an Apple Silicon macOS host')
    work = {'macos': args.mac_work.resolve(strict=True), 'windows': args.windows_work.resolve(strict=True)}
    output = args.output.absolute()
    if output.exists() or output.is_symlink() or not output.parent.is_dir():
        raise ValueError('output must be a new path in an existing external delivery directory')
    output = output.resolve()
    volume = ROOT.stat().st_dev
    if volume == Path.home().stat().st_dev or any(path.stat().st_dev != volume for path in [*work.values(), output.parent]):
        raise ValueError('use the same external volume as the native source')
    mac, win = work.values()
    if mac.is_relative_to(win) or win.is_relative_to(mac) or any(path.is_relative_to(ROOT) for path in [mac, win, output]):
        raise ValueError('use disjoint external build workspaces outside the source tree')
    for path in work.values():
        if not all((path/name).is_dir() for name in ('deps', 'qt', 'tmp')):
            raise ValueError('both build workspaces must have provisioned deps, qt and tmp directories')
    env, team = environments(args.mode, ROOT, os.environ)
    if args.preflight_only:
        return
    with tempfile.TemporaryDirectory(dir=output.parent, prefix='.desktop-') as temp:
        stage = Path(temp)
        snapshot = stage/'source'
        head, inventory = freeze_source(ROOT, snapshot)
        metadata = runpy.run_path(str(snapshot/'native/bench/preview_release.py'))
        delivery = stage/'delivery'
        delivery.mkdir()
        for label, directory in work.items():
            private = dict(env, ANKIDESK_WORK_DIR=str(directory), TMPDIR=str(directory/'tmp')+'/',
                           ZIG_GLOBAL_CACHE_DIR=str(directory/'zig-cache'), ZIG_LOCAL_CACHE_DIR=str(directory/'zig-local'))
            if team and label == 'windows':
                private['ANKIDESK_WINDOWS_SIGNER'] = str(snapshot/'scripts/windows/sign-with-signtool.py')
            # Existing scripts require staging beneath their corresponding work directory.
            with tempfile.TemporaryDirectory(dir=directory/'tmp', prefix='desktop-build-') as staging:
                package = Path(staging)/label
                subprocess.run([snapshot/'scripts'/label/'package.sh', package], check=True, cwd=snapshot, env=private)
                digests = checksums(package, EXPECTED[label])
                if team and label == 'macos':
                    app = package/'AnkiDesk Community Preview.app'
                    dmg = package/(MAC+'.dmg')
                    verify_bundle(app, team)
                    verify_signature(dmg, team)
                    validate_ticket(app)
                    validate_ticket(dmg)
                    subprocess.run(['/usr/bin/syspolicy_check', 'distribution', app], check=True, timeout=55)
                if team and label == 'windows':
                    signer = Path(private['ANKIDESK_WINDOWS_SIGNER'])
                    # The builder already verifies the included executable set and uninstaller.
                    # Recheck the final EXE with the same trusted adapter before assembling.
                    subprocess.run([signer, 'verify', package/(WIN+'.exe')], check=True, timeout=180, env=private)
                dest = delivery/label
                dest.mkdir()
                for name in (*digests, 'SHA256SUMS'):
                    shutil.copyfile(package/name, dest/name)
                checksums(dest, EXPECTED[label])
        artifacts = {label+'/'+name: digest for label, names in EXPECTED.items()
                     for name, digest in checksums(delivery/label, names).items()}
        manifest = {'format': 1, 'status': args.mode, 'published': False, 'version': metadata['VERSION'],
                    'build': metadata['BUILD'], 'source_git_head': head, 'source_scopes': SCOPES,
                    'source_files': inventory, 'artifact_sha256': artifacts,
                    'checks': {'macos_developer_id_and_notarization': bool(team), 'windows_authenticode': bool(team),
                               'system_install_and_device_interop': 'not run by this command'}}
        (delivery/'DESKTOP-DELIVERY.json').write_text(json.dumps(manifest, indent=2, sort_keys=True)+'\n')
        listed = artifacts | {'DESKTOP-DELIVERY.json': sha(delivery/'DESKTOP-DELIVERY.json')}
        (delivery/'SHA256SUMS').write_text(''.join(f'{d}  {n}\n' for n, d in sorted(listed.items())))
        publish(delivery, output)
    print(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mode', required=True, choices=('preview', 'signed-candidate'))
    parser.add_argument('--mac-work', required=True, type=Path)
    parser.add_argument('--windows-work', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--preflight-only', action='store_true')
    args = parser.parse_args()
    os.umask(0o077)
    build(args)


if __name__ == '__main__':
    main()
