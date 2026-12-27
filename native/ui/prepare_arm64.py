"""Prepare only verified build inputs for the native Windows ARM64 Qt frontend.

The target uses the MSYS2 CLANGARM64 build of Qt. The host only runs matching
macOS Qt tools, never a downloaded Windows program. No system installation.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess as sp
import tarfile
import tempfile

LOCK = Path(__file__).with_name('qt-arm64.lock.json')
PIN = json.loads(LOCK.read_text())
RUNTIME = PIN['runtime']
CONF = b'[Paths]\nPrefix=.\nQmlImports=qml\nPlugins=plugins\n'
SOURCES = 'https://repo.msys2.org/mingw/clangarm64/'
MIRRORS = ('https://mirrors.nju.edu.cn/msys2/mingw/clangarm64/',
           'https://mirrors.tuna.tsinghua.edu.cn/msys2/mingw/clangarm64/')
HOST = 'https://download.qt.io/online/qtsdkrepository/mac_x64/desktop/qt6_6121/qt6_6121/qt.qt6.6121.clang_64/'


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def obtain(cache, entry, fetch):
    file = cache/entry['name']
    if file.name != entry['name'] or file.is_symlink():
        raise ValueError('invalid archive path')
    if not file.exists() and fetch:
        sites = (HOST,) if entry == PIN['host'] else (SOURCES, *MIRRORS)
        for base in sites:
            with tempfile.TemporaryDirectory(dir=cache) as temporary:
                dest = Path(temporary)/'archive'
                result = sp.run(['curl', '-fsSL', '--proto', '=https', '--proto-redir', '=https',
                                 '--connect-timeout', '15', '--max-time', '180', '--max-filesize',
                                 str(entry['size']), '-o', dest, base+file.name])
                if result.returncode == 0 and sha(dest) == entry['sha256']:
                    dest.rename(file)
                    break
    if not file.is_file() or file.stat().st_size != entry['size'] or sha(file) != entry['sha256']:
        raise ValueError(f'Missing or incorrect Qt toolchain archive: {file}. Run prepare_arm64.py --fetch')
    return file


def unpack(root, cache):
    notices = bytearray()
    for name, spec in PIN['packages'].items():
        license_count = 0
        with tarfile.open(cache/spec['name'], 'r:zst') as archive:
            for item in archive:
                if not item.isfile():
                    continue
                rel = Path(item.name)
                if rel.is_absolute() or '..' in rel.parts:
                    raise ValueError('unsafe archive member')
                if item.name.startswith('clangarm64/share/licenses/') or item.name.endswith('/LICENSE'):
                    notices.extend(f'\n--- {name}: {item.name} ---\n'.encode())
                    notices.extend(archive.extractfile(item).read())
                    license_count += 1
                elif item.name.startswith(('clangarm64/include/qt6/', 'clangarm64/lib/libQt6',
                                           'clangarm64/share/qt6/qml/', 'clangarm64/share/qt6/plugins/platforms/',
                                           'clangarm64/bin/')):
                    archive.extract(item, root, filter='data')
        if not license_count:
            raise ValueError('missing license: '+name)
    (root/'notices.txt').write_bytes(notices)
    host = root/'host'
    host.mkdir()
    sp.run(['tar', '-xf', cache/PIN['host']['name'], '-C', host], check=True)
    (root/'lock.sha256').write_text(sha(LOCK))


def prepare(work, fetch):
    home = work/'qt/windows-arm64'
    cache = home/'cache'
    cache.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda spec: obtain(cache, spec, fetch), [*PIN['packages'].values(), PIN['host']]))
    sdk = home/'sdk'
    if not sdk.exists():
        with tempfile.TemporaryDirectory(dir=home) as tmp:
            root = Path(tmp)/'sdk'
            root.mkdir()
            unpack(root, cache)
            root.rename(sdk)
    if (sdk/'lock.sha256').read_text() != sha(LOCK):
        raise ValueError('Qt lock changed; explicitly refresh the external sdk directory')
    tools = {
        'host/libexec/moc': '3f0240c9e64ab7228bdcc6361e950850c50f52f0aa0c75e35fc72711d6f96127',
        'host/libexec/rcc': '4c7678276cacb17efdc068f8688ea4d04583b1f1788ec740a855da24734cd6f9',
        'host/lib/QtCore.framework/Versions/A/QtCore': '4acc4bc428c9b765b6ef858f2eb5d07321656773d9d8fdcf4d917c8a6b923307',
        'clangarm64/bin/Qt6Test.dll': 'dbb3845a2a3a221530bbbf1b273b9b8f45c047dc2e3d91ac63d9c928acc4cc4f',
        'clangarm64/share/qt6/plugins/platforms/qoffscreen.dll': 'c2b62e5c1c79f6a1d85adc1f7dad1acd7c32a422367477f4de034fc6ae128871',
    }
    for name, expected in tools.items():
        if not (sdk/name).resolve().is_relative_to(sdk.resolve()) or sha(sdk/name) != expected:
            raise ValueError('unexpected build or test tool: '+name)
    for tool in ('moc', 'rcc'):
        version = sp.check_output([sdk/'host/libexec'/tool, '-v'], stderr=sp.STDOUT, text=True)
        if PIN['qt'] not in version:
            raise ValueError('unexpected host Qt tools')
    return sdk


def stage(sdk, out):
    target = sdk/'clangarm64'
    for name, expected in RUNTIME.items():
        src = (target/('share/qt6' if '/' in name else 'bin'))/name
        if src.is_symlink() or sha(src) != expected:
            raise ValueError('incorrect ARM64 runtime: '+name)
        dest = out/name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dest)
    (out/'qt.conf').write_bytes(CONF)
    shutil.copyfile(sdk/'notices.txt', out/'THIRD-PARTY.txt')
    shutil.copyfile(LOCK, out/'components.json')
    print('Pinned ARM64 Qt runtime:', PIN['qt'], len(RUNTIME), 'dependencies and QML resources')


if __name__ == '__main__':
    os.umask(0o077)
    ap = argparse.ArgumentParser()
    ap.add_argument('--fetch', action='store_true', help='allow SHA-256 pinned downloads into external cache')
    args = ap.parse_args()
    work = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    if work.stat().st_dev != LOCK.stat().st_dev or work.stat().st_dev == Path.home().stat().st_dev:
        raise ValueError('external workspace required')
    stage(prepare(work, args.fetch), work/'bin/qt-arm64')
