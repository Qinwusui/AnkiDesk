#!/usr/bin/env python3
"""Validate an x64 native preview ZIP without extracting files."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'native/bench'))
from delivery import verify_windows

if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: verify-package.py NATIVE_PREVIEW.zip')
    verify_windows(Path(sys.argv[1]))
    print('PASS: x64 Agent, x64 and ARM64 Qt frontends, ARM64 codec helpers, native-only inventory, embedded manifest and SHA-256')
