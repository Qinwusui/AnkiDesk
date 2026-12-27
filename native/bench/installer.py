"""Build the per-user preview installer and independently inspect the compressed contents."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path, PureWindowsPath
import shutil
import shlex
import subprocess as sp
import sys
import tempfile
import zipfile
from delivery import application_images, verify_windows, inventory
import windows_signing
from preview_release import (PREDECESSOR, VERSION, WIN_BACKUP, WIN_BASE as PREVIOUS,
                             WIN_UNINSTALL as PREVIOUS_UNINSTALLER)


# The unsigned preview is not an update trust anchor. Allow replacing only
# an exact, known offline distribution, never an arbitrary local manifest.
def guard(folder, script, sandbox, test_previous, signer):
    manifest = (folder/'payload/manifest.json').read_bytes()
    candidate = hashlib.sha256(manifest).hexdigest()
    if not sandbox and candidate == PREVIOUS:
        raise ValueError('the published baseline is not a new preview')
    if test_previous is not None and (not sandbox or not re.fullmatch('[0-9a-f]{64}', test_previous)):
        raise ValueError('alternative uninstaller digests are restricted to the test sandbox')
    version = PREDECESSOR if candidate == PREVIOUS else VERSION
    definitions = dict(candidate=candidate, previous=PREVIOUS, previousUninstaller=test_previous or PREVIOUS_UNINSTALLER,
                       previousMarker='io.github.ankidesk.native.preview/'+PREDECESSOR,
                       marker='io.github.ankidesk.native.preview/'+version)
    header = ['#pragma once', 'namespace setup {', f'constexpr size_t fileCount = {len(inventory(False))};']
    for key, value in definitions.items():
        header.append(f'constexpr char {key}[] = {json.dumps(value)};')
    header.append(f'constexpr wchar_t previousSuffix[] = L"{WIN_BACKUP}";')
    if sandbox:
        header.extend(['#define SETUP_FIXTURE 1', 'constexpr wchar_t sandbox[] = L'+json.dumps(sandbox.replace('/', chr(92)))+';'])
    (folder/'setup_input.hpp').write_text('\n'.join([*header, '}', '']))
    (folder/'version.nsh').write_text(f'!define SETUP_VERSION "{version}"\n'
                                      f'!define PRIOR_VERSION "{PREDECESSOR}"\n!define PRIOR_SUFFIX "{WIN_BACKUP}"\n')
    workspace = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    deps = workspace/'deps'
    guard_exe = folder/'AnkiDeskSetupGuard.exe'
    resource_dir = workspace/'build/preview'
    resource_dir.mkdir(parents=True, exist_ok=True)
    # The guard only reads current-user files. Explicitly keep it at the same
    # privilege as the wizard: the default process launch can fail in a
    # limited interactive Windows ARM64 session without this manifest.
    with tempfile.TemporaryDirectory(prefix='setup-guard-resource-', dir=resource_dir) as tmp:
        resource = Path(tmp)/'setup-guard.obj'
        script_dir = script.parent
        compiler = Path(__file__).resolve().parents[1]/'windows-resource.sh'
        sp.run(['/bin/bash', compiler, script.with_name('setup_guard.rc'), resource], cwd=script_dir,
               env=dict(os.environ, ANKIDESK_WORK_DIR=str(workspace)), check=True)
        sp.run([deps/'cross/c++', '-std=c++20', '-Os', '-s', '-Wl,--subsystem,windows', '-Wall', '-Wextra', '-Werror',
                '-I'+str(folder), '-I'+str(deps/'prefix/include'), script.with_name('setup_guard.cpp'), resource,
                '-lbcrypt', '-lshell32', '-o', guard_exe], check=True)
    if script.with_name('setup_guard.manifest').read_bytes() not in guard_exe.read_bytes():
        raise ValueError('per-user installer guard launch manifest is missing')
    if signer is not None:
        windows_signing.sign(signer, guard_exe)
    return hashlib.sha256(guard_exe.read_bytes()).hexdigest()


def generate(folder):
    paths = set(map(PureWindowsPath, inventory(False) | {'manifest.json'}))
    folders = sorted({parent for path in paths for parent in path.parents if parent.parts},
                     key=lambda p: (len(p.parts), p))
    install = []
    remove = [fr'!insertmacro CheckDirectory "$INSTDIR\{p}"' for p in folders]
    remove.extend(fr'!insertmacro CheckFile "$INSTDIR\{path}"' for path in sorted(paths))
    remove.extend(['Call un.RemoveLoginItem', 'ClearErrors'])
    for parent in [PureWindowsPath(), *folders]:
        suffix = '\\'+str(parent) if parent.parts else ''
        install.append(fr'SetOutPath "$INSTDIR{suffix}"')
        for path in sorted(p for p in paths if p.parent == parent):
            install.append('File "${BUILD}/payload/'+path.as_posix()+'"')
            remove.append(fr'Delete "$INSTDIR\{path}"')
    remove.append('IfErrors locked')
    remove.extend(fr'RMDir "$INSTDIR\{p}"' for p in reversed(folders))
    # An inactive, verified image is still removed file-by-file. Never
    # recursively delete a sibling directory or follow an unexpected link.
    discard = [line.replace('$INSTDIR', '$R7') for line in remove if line.startswith('Delete ')]
    discard += ['Delete "$R7\\Uninstall.exe"', 'Delete "$R7\\.ankidesk-preview"',
                '!ifdef TEST_SANDBOX', 'Delete "$R7\\.installer-test"', '!endif']
    discard += [fr'RMDir "$R7\{p}"' for p in reversed(folders)]
    discard.append('RMDir "$R7"')
    for name, lines in [('install', install), ('uninstall', remove), ('discard', discard)]:
        (folder/(name+'.nsh')).write_text('\n'.join(lines)+'\n')


def verify(archive, exe, folder, seven, sandbox, guard_sha):
    sp.run([seven, 'x', '-y', '-o'+str(folder), exe], stdout=sp.PIPE, check=True)
    with zipfile.ZipFile(archive) as z:
        files = {p.relative_to(folder).as_posix() for p in folder.rglob('*') if p.is_file()}
        extra = files - set(z.namelist())
        expected = {'$PLUGINSDIR/Uninstall.exe', '$PLUGINSDIR/AnkiDeskSetupGuard.exe', '$PLUGINSDIR/System.dll', '$PLUGINSDIR/modern-wizard.bmp',
                    '$PLUGINSDIR/nsDialogs.dll'}
        if sandbox:
            expected.add('.installer-test')
        if extra != expected:
            raise ValueError('Unexpected installer content: '+repr(extra))
        guard_image = (folder/'$PLUGINSDIR/AnkiDeskSetupGuard.exe').read_bytes()
        if hashlib.sha256(guard_image).hexdigest() != guard_sha or not guard_image.startswith(b'MZ'):
            raise ValueError('incorrect installation guard')
        if not sandbox and (b'AdeskM0' in guard_image or 'AdeskM0'.encode('utf-16le') in guard_image):
            raise ValueError('a sandbox guard cannot ship')
        for name in z.namelist():
            if hashlib.sha256((folder/name).read_bytes()).digest() != hashlib.sha256(z.read(name)).digest():
                raise ValueError('Incorrect installed payload: '+name)
    print('PASS: AnkiDeskPreview.exe extracted, all payload files match native ZIP')


def build(archive, dest, *, sandbox=None, test_previous=None, signer=None):
    if signer is not None and sandbox is not None:
        raise ValueError('distribution signing requires the standard installer')
    w = Path(os.environ['ANKIDESK_WORK_DIR'])
    if dest.exists() or not dest.resolve().is_relative_to(w.resolve()) or dest.suffix != '.exe':
        raise ValueError('Use a new EXE path in the external workspace')
    nsis = w/'deps/makensis/3.13'
    seven = w/'deps/sevenzip/26.06_1/libexec/7zz'
    script = Path(__file__).resolve().parents[2]/'scripts/windows/setup.nsi'
    with tempfile.TemporaryDirectory(dir=w/'tmp') as temp:
        folder = Path(temp)
        source = folder/'verified.zip'
        shutil.copyfile(archive, source)
        verify_windows(source)
        with zipfile.ZipFile(source) as z:
            for name in sorted(inventory(False) | {'manifest.json'}):
                z.extract(name, folder/'payload')
        generate(folder)
        env = dict(os.environ, NSISDIR=str(nsis/'share/nsis'))
        flags = []
        if sandbox is not None:
            if not re.fullmatch(r'AdeskM0[0-9a-f]{10}/install[0-9a-f]{10}', sandbox) or not dest.resolve().is_relative_to((w/'tmp').resolve()):
                raise ValueError('not an isolated install probe')
            (folder/'.installer-test').write_text('isolated installer')
            flags.append('-DTEST_SANDBOX='+sandbox.replace('/', '\\'))
        if signer is not None:
            for name in sorted(application_images()):
                windows_signing.verify(signer, folder/'payload'/name)
            env['ANKIDESK_WINDOWS_SIGNER'] = str(signer)
            env['ANKIDESK_WINDOWS_UNINSTALL_COMMAND'] = shlex.join([
                sys.executable, '-B', str(Path(windows_signing.__file__).resolve()), 'uninstaller'])
            env['TMPDIR'] = str(folder)
            flags.append('-DDISTRIBUTION_SIGN')
        guard_sha = guard(folder, script, sandbox, test_previous, signer)
        sp.run([nsis/'bin/makensis', '-NOCONFIG', '-V2', '-WX', *flags, '-DBUILD='+temp, script], env=env, check=True)
        exe = folder/'AnkiDeskPreview.exe'
        if signer is not None:
            windows_signing.sign(signer, exe)
        extracted = folder/'extracted'
        verify(source, exe, extracted, seven, sandbox, guard_sha)
        if signer is not None:
            windows_signing.verify(signer, extracted/'$PLUGINSDIR/Uninstall.exe')
        with dest.open('xb') as out, exe.open('rb') as inp:
            shutil.copyfileobj(inp, out)
        return hashlib.sha256((folder/'extracted/$PLUGINSDIR/Uninstall.exe').read_bytes()).hexdigest()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('zip', type=Path)
    parser.add_argument('exe', type=Path)
    args = parser.parse_args()
    build(args.zip, args.exe, signer=windows_signing.command())
