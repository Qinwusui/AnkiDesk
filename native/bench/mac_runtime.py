"""Build pinned macOS static dependencies without changing any installed library."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess as sp
import tarfile
import tempfile

from mac_target import MINIMUM, archive

NATIVE = Path(__file__).resolve().parents[1]
SOURCES = {
    'openssl-4.0.3.tar.gz':'325b5c806167c13b40b1ffeadfe0248197c00eccc4cf123ec1e28d2d2fd216d9',
    'libsodium-1.0.21.tar.gz':'9e4285c7a419e82dedb0be63a72eea357d6943bc3e28e6735bf600dd4883feaf',
    'curl-8.19.0.tar.xz':'4eb41489790d19e190d7ac7e18e82857cdd68af8f4e66b292ced562d333f11df',
}
ARCHIVES = ('libssl.a','libcrypto.a','libsodium.a','libcurl.a')


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f,'sha256').hexdigest()


def prefix(work):
    return work/'deps'/('macos-arm64-'+MINIMUM+'-v2')


def inventory(path):
    files = [path/'lib'/name for name in ARCHIVES]
    for lib in files:
        archive(lib)
    files.extend(path/name for name in ('LICENSE.txt','libsodium.txt','curl.txt'))
    files.extend(f for f in (path/'include').rglob('*') if f.is_file())
    if not all((path/'include'/n).is_file() for n in ('curl/curl.h','sodium.h','openssl/ssl.h')):
        raise ValueError('missing native headers')
    if any(x.is_symlink() for x in path.rglob('*')):
        raise ValueError('redirected runtime file')
    return {f.relative_to(path).as_posix():sha(f) for f in sorted(files)}


def verify(work):
    path = prefix(work)
    if not (path/'runtime.json').is_file():
        raise ValueError('missing pinned macOS dependencies: run python3 -B native/bench/mac_runtime.py --build')
    manifest = json.loads((path/'runtime.json').read_text())
    expected = dict(minimum=MINIMUM, arch='arm64', sources=SOURCES, files=inventory(path))
    if manifest != expected:
        raise ValueError('macOS dependency inputs changed; build a fresh runtime')
    return path


def build(work):
    target = prefix(work)
    if platform.system() != 'Darwin' or platform.machine()!='arm64':
        raise RuntimeError('use an Apple Silicon build machine')
    if (work.parent!=NATIVE.parent.parent or work.stat().st_dev==Path.home().stat().st_dev or
            any(p.stat().st_dev!=work.stat().st_dev for p in [work/'tmp',work/'deps'])):
        raise ValueError('external build directory required')
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    for filename,digest in SOURCES.items():
        if sha(work/'deps'/filename)!=digest:
            raise ValueError('wrong source archive: '+filename)
    # Keep paths and system-wide package managers out of the link closure.
    env = dict(os.environ, MACOSX_DEPLOYMENT_TARGET=MINIMUM, CC='clang', CXX='clang++',
               CFLAGS='-Os -mmacosx-version-min='+MINIMUM)
    for variable in ('CMAKE_PREFIX_PATH','PKG_CONFIG_PATH','CPPFLAGS','LDFLAGS','LIBRARY_PATH','CPATH'):
        env.pop(variable,None)
    with tempfile.TemporaryDirectory(dir=work/'tmp',prefix='mac-runtime-') as tmp:
        root = Path(tmp)
        dst = root/'runtime'
        for filename in SOURCES:
            with tarfile.open(work/'deps'/filename) as tar:
                tar.extractall(root,filter='data')
        def run(folder,*args):
            sp.run(list(map(str,args)),cwd=folder,env=env,check=True)
        ssl = root/'openssl-4.0.3'
        run(ssl,'perl','Configure','darwin64-arm64-cc','no-shared','no-module','no-tests','no-legacy',
            '--openssldir=/etc/ssl','--prefix=/usr/local')
        run(ssl,'make','-j4','build_libs')
        (dst/'lib').mkdir(parents=True)
        for name in ('libssl.a','libcrypto.a'):
            shutil.copyfile(ssl/name,dst/'lib'/name)
        shutil.copytree(ssl/'include/openssl',dst/'include/openssl',ignore=shutil.ignore_patterns('*.in'))
        shutil.copyfile(ssl/'LICENSE.txt',dst/'LICENSE.txt')
        sodium = root/'libsodium-1.0.21'
        run(sodium,'./configure','--prefix='+str(dst),'--disable-shared','--enable-static',
            '--disable-dependency-tracking','--disable-asm','--disable-ssp')
        run(sodium,'make','-j4','install')
        shutil.copyfile(sodium/'LICENSE',dst/'libsodium.txt')
        curl = root/'curl-8.19.0'
        disabled = 'DICT FILE FTP GOPHER IMAP LDAP LDAPS MQTT POP3 RTSP SMB SMTP TELNET TFTP'.split()
        # TLS diagnostics use __FILE__. Keep absolute build paths and the
        # machine's account name out of the published Agent.
        run(root,'cmake','-G','Ninja','-S',curl,'-B','curl-build','-DCMAKE_BUILD_TYPE=Release',
            '-DCMAKE_C_FLAGS=-Os -ffile-prefix-map='+str(curl)+'=curl-8.19.0',
            '-DCMAKE_INSTALL_PREFIX='+str(dst), '-DCMAKE_OSX_DEPLOYMENT_TARGET='+MINIMUM,
            # The SDK 27 link probe succeeds for pipe2 even when targeting 14.
            # Select libcurl's own portable path, never suppress availability errors.
            '-DHAVE_PIPE2=OFF','-DCMAKE_OSX_ARCHITECTURES=arm64','-DBUILD_SHARED_LIBS=OFF','-DBUILD_TESTING=OFF',
            '-DBUILD_CURL_EXE=OFF','-DBUILD_LIBCURL_DOCS=OFF','-DBUILD_MISC_DOCS=OFF',
            '-DCURL_USE_OPENSSL=ON','-DOPENSSL_USE_STATIC_LIBS=TRUE','-DOPENSSL_ROOT_DIR='+str(dst),
            '-DOPENSSL_INCLUDE_DIR='+str(dst/'include'),'-DOPENSSL_SSL_LIBRARY='+str(dst/'lib/libssl.a'),
            '-DOPENSSL_CRYPTO_LIBRARY='+str(dst/'lib/libcrypto.a'),'-DCURL_CA_BUNDLE=/etc/ssl/cert.pem',
            '-DCURL_CA_PATH=none','-DCURL_DISABLE_OPENSSL_AUTO_LOAD_CONFIG=ON','-DCURL_USE_PKGCONFIG=OFF',
            '-DCURL_USE_LIBPSL=OFF','-DCURL_USE_LIBSSH2=OFF','-DCURL_ZLIB=OFF','-DCURL_BROTLI=OFF',
            '-DCURL_ZSTD=OFF','-DUSE_LIBIDN2=OFF','-DUSE_NGHTTP2=OFF','-DCURL_DISABLE_WEBSOCKETS=OFF',
            *['-DCURL_DISABLE_'+name+'=ON' for name in disabled])
        run(root,'cmake','--build','curl-build','--parallel','4','--target','install')
        shutil.copyfile(curl/'COPYING',dst/'curl.txt')
        for item in (dst/'lib').iterdir():
            if item.name not in ARCHIVES:
                if item.is_dir():
                    shutil.rmtree(item)
                else:
                    item.unlink()
        for extra in ('bin','share'):
            if (dst/extra).is_dir():
                shutil.rmtree(dst/extra)
        manifest = dict(minimum=MINIMUM, arch='arm64', sources=SOURCES, files=inventory(dst))
        (dst/'runtime.json').write_text(json.dumps(manifest,indent=2)+'\n')
        dst.rename(target)
    return verify(work)


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--build',action='store_true')
    args=parser.parse_args()
    os.umask(0o077)
    workspace=Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    print((build if args.build else verify)(workspace))
