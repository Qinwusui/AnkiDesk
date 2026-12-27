"""Run the configured Windows release signer on private staging copies."""
import argparse
import os
from pathlib import Path
import struct
import subprocess


def command():
    value = os.environ.get('ANKIDESK_WINDOWS_SIGNER')
    if value is None:
        return None
    executable = Path(value)
    if not executable.is_absolute() or not executable.is_file() or not os.access(executable, os.X_OK):
        raise ValueError('ANKIDESK_WINDOWS_SIGNER must name an absolute executable path')
    return executable


def preflight(signer):
    subprocess.run([signer, 'preflight'], check=True, timeout=45)


def verify(signer, path):
    # This local check only requires an embedded certificate table. The signer
    # independently verifies the certificate, timestamp and Authenticode hash.
    data = path.read_bytes()
    if len(data) < 64 or data[:2] != b'MZ':
        raise ValueError(f'Expected a PE image: {path.name}')
    pe, = struct.unpack_from('<I', data, 60)
    if pe+24 > len(data) or data[pe:pe+4] != b'PE\0\0':
        raise ValueError(f'Invalid PE image: {path.name}')
    header = pe+24
    size, = struct.unpack_from('<H', data, pe+20)
    magic = data[header:header+2]
    directories = {b'\x0b\x01': 96, b'\x0b\x02': 112}.get(magic)
    if directories is None or directories+40 > size or header+size > len(data):
        raise ValueError(f'Invalid PE optional header: {path.name}')
    count, = struct.unpack_from('<I', data, header+directories-4)
    start, length = struct.unpack_from('<II', data, header+directories+32)
    if count < 5 or not start or start % 8 or length <= 8 or start+length != len(data):
        raise ValueError(f'Missing embedded Authenticode signature: {path.name}')
    subprocess.run([signer, 'verify', path], check=True, timeout=180)


def sign(signer, path):
    subprocess.run([signer, 'sign', path], check=True, timeout=180)
    verify(signer, path)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    commands.add_parser('preflight')
    uninstaller = commands.add_parser('uninstaller')
    uninstaller.add_argument('path', type=Path)
    args = parser.parse_args()
    signer = command()
    if signer is None:
        parser.error('a Windows distribution signer is required')
    if args.action == 'preflight':
        preflight(signer)
    else:
        sign(signer, args.path)
