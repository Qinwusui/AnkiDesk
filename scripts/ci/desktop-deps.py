#!/usr/bin/env python3
"""Materialize only SHA-256 checked third-party inputs in a disposable build workspace."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess as sp
import tempfile

LOCK = Path(__file__).with_name('desktop.lock.json')
CURL = ['curl', '--proto', '=https', '--proto-redir', '=https', '-fsSL', '--retry', '3',
        '--connect-timeout', '20', '--max-time', '480']


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def fetch(work, name, spec):
    path = work/name
    if path.is_symlink() or not path.resolve().is_relative_to(work):
        raise ValueError('Invalid input path')
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        if digest(path) != spec['sha256']:
            raise ValueError(f'Unverified existing input: {name}')
        return
    url = spec['url']
    headers = ''
    if url.startswith('https://ghcr.io/v2/homebrew/core/'):
        # Anonymous pull token, not the repository's Actions credential.
        package = path.name.removesuffix('.tar.gz')
        endpoint = 'https://ghcr.io/token?service=ghcr.io&scope=repository:homebrew/core/' + package + ':pull'
        token = json.loads(sp.check_output([*CURL, endpoint]))['token']
        headers = 'Authorization: Bearer ' + token + '\n'
    print('Fetching', name, flush=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        tmp = Path(folder)/'download'
        sp.run([*CURL, '--header', '@-', '-o', tmp, url], input=headers, text=True, check=True)
        if digest(tmp) != spec['sha256']:
            raise ValueError(f'Digest mismatch: {name}')
        tmp.rename(path)


def extract(archive, destination):
    destination.mkdir(exist_ok=True, parents=True)
    sp.run(['/usr/bin/tar', '-xf', archive, '-C', destination], check=True)


def cross_compiler(deps):
    tools = deps/'cross'
    tools.mkdir()
    for name in ('ar', 'ranlib', 'cc', 'c++', 'rc'):
        flags = ' -target x86_64-windows-gnu -O2' if name in ('cc', 'c++') else ''
        path = tools/name
        path.write_text('#!/bin/sh\nexec "${ANKIDESK_WORK_DIR:?}/deps/ziglang/zig" ' + name + flags + ' "$@"\n')
        path.chmod(0o700)
    (tools/'toolchain.cmake').write_text('''set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "${CMAKE_CURRENT_LIST_DIR}/cc")
set(CMAKE_CXX_COMPILER "${CMAKE_CURRENT_LIST_DIR}/c++")
set(CMAKE_AR "${CMAKE_CURRENT_LIST_DIR}/ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${CMAKE_CURRENT_LIST_DIR}/ranlib" CACHE FILEPATH "")
set(CMAKE_RC_COMPILER "${CMAKE_CURRENT_LIST_DIR}/rc")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
''')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('target', choices=('macos', 'windows'))
    target = parser.parse_args().target
    work = Path(os.environ['ANKIDESK_WORK_DIR']).resolve(strict=True)
    if work.stat().st_dev == Path.home().stat().st_dev or work.parent != LOCK.resolve().parents[3]:
        raise ValueError('Use a fresh build volume with sibling source and work directories')
    lock = json.loads(LOCK.read_text())
    files = lock['common'] | lock[target]
    with ThreadPoolExecutor(4) as pool:
        tasks = [pool.submit(fetch, work, name, spec) for name, spec in files.items()]
        for task in tasks:
            task.result()
    for name in files:
        if name.endswith('.7z'):
            extract(work/name, work/name.split('-')[0])
    deps = work/'deps'
    if target == 'macos':
        extract(deps/'rtc/webrtc.macos_arm64.tar.gz', deps/'rtc')
    else:
        for name in ['curl-8.19.0.tar.xz', 'libsodium-1.0.21.tar.gz', 'libsodium-1.0.21-mingw.tar.gz',
                     'zigmac.whl', 'makensis.tar.gz', 'sevenzip.tar.gz']:
            extract(deps/name, deps)
        (deps/'ziglang/zig').chmod(0o700)
        cross_compiler(deps)


if __name__ == '__main__':
    os.umask(0o077)
    main()
