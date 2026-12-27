"""Materialize pinned RTC sources outside the repository; no downloads or installs."""
import hashlib
import os
from pathlib import Path
import subprocess as sp
import sys
import tarfile
import tempfile
import zipfile


def check(path, expected):
    if not path.is_file() or path.is_symlink():
        raise ValueError('Missing pinned source: '+str(path))
    with path.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != expected:
            raise ValueError('Unexpected source digest: '+str(path))


def main():
    w = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    root = w/'rtc'
    if root.is_symlink() or w.stat().st_dev == Path.home().stat().st_dev:
        raise ValueError('Need a private external build area')
    archive = w/'deps/dc/validation/src.zip'
    check(archive, '237bef682765b9cdc455b705618e2bae9468bb68673ce5c4b1c510dad978beff')
    patch = Path(__file__).resolve().with_name('datachannel-ice.patch')
    # A clean staging copy also verifies that the patch still applies. Only
    # replace modified inputs so that Ninja can reuse up-to-date objects.
    source = root/'source'
    if source.is_symlink():
        raise ValueError('Unexpected RTC source symlink')
    with tempfile.TemporaryDirectory(dir=root) as temp, zipfile.ZipFile(archive) as z:
        stage = Path(temp)
        z.extractall(stage)
        sp.run(['git', 'apply', '--whitespace=nowarn', patch], cwd=stage, check=True)
        expected = {f.filename for f in z.infolist() if not f.is_dir()}
        if source.exists():
            for p in source.rglob('*'):
                if p.is_symlink() or (not p.is_dir() and str(p.relative_to(source)) not in expected):
                    raise ValueError('Unexpected RTC source entry: '+str(p))
        for name in expected:
            path, clean = source/name, stage/name
            if not path.exists() or clean.read_bytes() != path.read_bytes():
                path.parent.mkdir(parents=True, exist_ok=True)
                os.replace(clean, path)
    if sys.argv[1] == 'win':
        ssl = w/'deps/dc/openssl-3.5.10.tar.gz'
        check(ssl, '809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03')
        folder = root/'openssl-3.5.10'
        if folder.is_symlink():
            raise ValueError('Unexpected OpenSSL source symlink')
        if not folder.exists():
            with tempfile.TemporaryDirectory(dir=root) as temp, tarfile.open(ssl) as tar:
                tar.extractall(temp, filter='data')
                os.replace(Path(temp)/folder.name, folder)


if __name__ == '__main__':
    main()
