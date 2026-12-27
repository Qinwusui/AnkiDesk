"""Build the same native Windows payload under three NSIS compression layouts for diagnosis."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'native/bench'))
from installer import build


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def report(work, archive, image):
    extractor = work/'deps/sevenzip/26.06_1/libexec/7zz'
    with tempfile.TemporaryDirectory(dir=work/'tmp') as tmp, ZipFile(archive) as source:
        root = Path(tmp)
        subprocess.run([extractor, 'x', '-y', '-o'+tmp, image], check=True, stdout=subprocess.DEVNULL)
        payload = set(source.namelist())
        for name in payload:
            if hashlib.sha256(source.read(name)).hexdigest() != sha(root/name):
                raise ValueError(f'{image.name}: changed payload {name}')
        helpers = {}
        for path in root.rglob('*'):
            name = path.relative_to(root).as_posix()
            if path.is_file() and name not in payload:
                helpers[name] = sha(path)
    return dict(sha256=sha(image), bytes=image.stat().st_size, files=len(payload)-1, helpers=helpers)


def build_variant(work, archive, target, variant, directory):
    # Redirect only the build-time compiler's .nsi input. The installer
    # builder still extracts and verifies the output, and compiles its guard
    # from the original sources using the original manifest and version pins.
    source = ROOT/'scripts/windows/setup.nsi'
    nsis = work/'deps/makensis/3.13/bin/makensis'
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        overlay = Path(tmp)/source.name
        script = source.read_bytes()
        result, count = re.subn(rb'(?m)^  SetCompressor (?:/SOLID )?lzma$', b'  SetCompressor '+variant, script)
        if count != 1:
            raise ValueError('diagnostic requires one LZMA directive for the normal installer')
        overlay.write_bytes(result)
        for name in ('transaction.nsh', 'AnkiDesk.ico'):
            shutil.copyfile(source.parent/name, overlay.parent/name)
        run = subprocess.run
        calls = 0

        def compile_once(args, **kwargs):
            nonlocal calls
            if Path(args[0]) == nsis:
                if Path(args[-1]) != source or calls != 0:
                    raise ValueError('unexpected installer compiler invocation')
                args = [*args[:-1], overlay]
                calls += 1
            return run(args, **kwargs)

        with patch.object(subprocess, 'run', compile_once):
            build(archive, target)
        if calls != 1:
            raise ValueError('compressor variant was not used')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('zip', type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    work = Path(os.environ['ANKIDESK_WORK_DIR']).resolve()
    if work.stat().st_dev != ROOT.stat().st_dev or work.stat().st_dev == Path.home().stat().st_dev:
        raise ValueError('use the external worktree')
    archive = args.zip.resolve(strict=True)
    if not archive.is_file():
        raise ValueError('missing native preview ZIP')
    output = Path(tempfile.mkdtemp(prefix='installer-compress-', dir=work/'tmp'))
    print(output, flush=True)
    variants = {}
    for name, mode in [('solid', b'/SOLID lzma'), ('split-lzma', b'lzma'), ('split-zlib', b'zlib')]:
        image = output/(name+'.exe')
        build_variant(work, archive, image, mode, output)
        variants[name] = report(work, archive, image)
    uninstaller = '$PLUGINSDIR/Uninstall.exe'
    helpers = {name: digest for name, digest in variants['solid']['helpers'].items() if name != uninstaller}
    if any({name: digest for name, digest in variant['helpers'].items() if name != uninstaller} != helpers
           for variant in variants.values()):
        raise ValueError('the variants differ in helpers other than their uninstallers')
    (output/'comparison.json').write_text(json.dumps(dict(archive=sha(archive), variants=variants), indent=2)+'\n')
    print('PASS variants retain the same verified payload and installation guard')


if __name__ == '__main__':
    main()
