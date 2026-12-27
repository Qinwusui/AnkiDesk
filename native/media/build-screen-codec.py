"""Build only the pinned ARM64 screen encoder. Never run a downloaded binary or fetch in a build."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile


SOURCE = 'openh264-2.7.0'
SHA256 = '5178775c8b440073e70920e97d195efff721c0e56d0a78cc82c919e95d54924d'


def build():
    os.umask(0o077)
    work = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    build_dir = work/'build'
    if (work.stat().st_dev == Path.home().stat().st_dev or work.stat().st_dev != Path(__file__).stat().st_dev
            or build_dir.is_symlink() or (work/'cache').is_symlink()):
        raise ValueError('requires an external build directory')
    archive = work/'cache'/(SOURCE+'.tar.gz')
    if archive.is_symlink() or not archive.is_file():
        raise ValueError(f'Provide {archive} as described in native/README.md')
    build_dir.mkdir(exist_ok=True)
    output = build_dir/'screen-arm64'
    if output.is_symlink() or (output.exists() and not output.is_dir()):
        raise ValueError('invalid encoder build directory')
    zig = work/'deps/ziglang/zig'
    with tempfile.TemporaryDirectory(dir=build_dir) as tmp, archive.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != SHA256:
            raise ValueError('unexpected OpenH264 source digest')
        stream.seek(0)
        with tarfile.open(fileobj=stream, mode='r:gz') as tar:
            for member in tar:
                # Skip external test vectors, prebuilt packages and unrelated tool sources.
                relative = Path(member.name).relative_to(SOURCE)
                if relative.parts and relative.parts[0] in ('codec', 'Makefile', 'build', 'LICENSE'):
                    if not (member.isreg() or member.isdir()):
                        raise ValueError('unexpected link in codec sources')
                    tar.extract(member, tmp, filter='data')
        root = Path(tmp)/SOURCE
        cc = f'{zig} cc -target aarch64-windows-gnu -O3'
        subprocess.run(['make', '-j3', 'OS=mingw_nt', 'ARCH=arm64', 'USE_ASM=Yes', 'V=No', 'CC='+cc,
                        'CCAS='+cc, f'CXX={zig} c++ -target aarch64-windows-gnu -O3', f'AR={zig} ar',
                        'libcommon.a', 'libencoder.a', 'libprocessing.a'], cwd=root, check=True)
        stage = Path(tmp)/'compiled'
        stage.mkdir()
        for file in ('libcommon.a', 'libencoder.a', 'libprocessing.a', 'LICENSE'):
            shutil.copyfile(root/file, stage/file)
        shutil.copytree(root/'codec/api/wels', stage/'wels')
        if output.exists():
            allowed = {'libcommon.a', 'libencoder.a', 'libprocessing.a', 'LICENSE', 'wels'}
            if any(item.name not in allowed or item.is_symlink() for item in output.iterdir()):
                raise ValueError('unexpected entry in private codec build directory')
            shutil.rmtree(output)
        stage.rename(output)


if __name__ == '__main__':
    build()
