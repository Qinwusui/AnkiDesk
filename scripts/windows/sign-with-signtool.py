#!/usr/bin/env python3
"""Use SignTool on an explicitly configured Windows signer over SSH."""
import argparse
import base64
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import struct
import subprocess
import tempfile
from urllib.parse import urlsplit

BOOTSTRAP = r'''
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
try {
    $stream = [Console]::OpenStandardInput()
    $reader = [IO.BinaryReader]::new($stream)
    $length = $reader.ReadInt32()
    if ($length -lt 1 -or $length -gt 65536) { throw 'Invalid signing request' }
    $body = $reader.ReadBytes($length)
    if ($body.Length -ne $length) { throw 'Incomplete signing request' }
    $script = [Text.Encoding]::UTF8.GetString($body)
    & ([scriptblock]::Create($script)) $stream
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
'''


def request(operation, path):
    host = os.environ.get('ANKIDESK_SIGNTOOL_HOST', '')
    tool = os.environ.get('ANKIDESK_SIGNTOOL_PATH', '')
    thumbprint = os.environ.get('ANKIDESK_SIGNTOOL_THUMBPRINT', '')
    tsa = os.environ.get('ANKIDESK_SIGNTOOL_TIMESTAMP_URL', '')
    if not re.fullmatch(r'(?:[a-zA-Z0-9_.-]+@)?[a-zA-Z0-9][a-zA-Z0-9_.-]*', host):
        raise ValueError('ANKIDESK_SIGNTOOL_HOST must be a Windows SSH host or alias')
    if not PureWindowsPath(tool).is_absolute() or PureWindowsPath(tool).name.lower() != 'signtool.exe':
        raise ValueError('ANKIDESK_SIGNTOOL_PATH must be an absolute Windows SDK SignTool path')
    if not re.fullmatch(r'[a-fA-F0-9]{40}', thumbprint):
        raise ValueError('ANKIDESK_SIGNTOOL_THUMBPRINT must be the Windows certificate store thumbprint')
    endpoint = urlsplit(tsa)
    if endpoint.scheme != 'https' or not endpoint.hostname or endpoint.username or endpoint.password or endpoint.fragment:
        raise ValueError('ANKIDESK_SIGNTOOL_TIMESTAMP_URL must be an HTTPS RFC 3161 endpoint')
    args = ["'" + value.replace("'", "''") + "'" for value in (operation, tool, thumbprint, tsa)]
    signer = Path(__file__).with_suffix('.ps1').read_text()
    payload = ('param($stream)\n& {\n'+signer+'\n} $stream '+' '.join(args)).encode('utf-8')
    encoded = base64.b64encode(BOOTSTRAP.encode('utf-16le')).decode('ascii')
    ssh = ['/usr/bin/ssh', '-T', '-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes',
           '-o', 'ConnectTimeout=10', host, 'powershell.exe', '-NoProfile', '-NonInteractive', '-EncodedCommand', encoded]
    with tempfile.TemporaryFile() as stdin:
        stdin.write(struct.pack('<I', len(payload)))
        stdin.write(payload)
        if path is not None:
            with path.open('rb') as image:
                shutil.copyfileobj(image, stdin)
        stdin.seek(0)
        if operation != 'sign':
            subprocess.run(ssh, stdin=stdin, stdout=subprocess.DEVNULL, check=True, timeout=150)
            return
        with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
            result = Path(tmp)/path.name
            with result.open('xb') as out:
                subprocess.run(ssh, stdin=stdin, stdout=out, check=True, timeout=150)
            if result.stat().st_size <= path.stat().st_size:
                raise ValueError(f'SignTool did not return a signed image for {path.name}')
            result.replace(path)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('preflight', 'sign', 'verify'))
    parser.add_argument('path', type=Path, nargs='?')
    args = parser.parse_args()
    if (args.operation == 'preflight') != (args.path is None):
        parser.error('sign and verify require a PE image path')
    request(args.operation, args.path)
