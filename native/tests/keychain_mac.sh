#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]]
b=$(mktemp -d "$w/tmp/keyguard-bin-XXXXXXXX")
trap 'rm -rf "$b"' EXIT
args=(-std=c++20 -I"$w/deps/prefix/include" -Wall -Wextra -Werror -Wno-deprecated-declarations -fsanitize=address,undefined -fno-omit-frame-pointer)
clang++ "${args[@]}" -c agent/identity.cpp -o "$b/identity.o"
for v in 1 2; do
  clang++ "${args[@]}" -fobjc-arc -DAD_KEY_FIXTURE=$v tests/keychain_mac.mm "$b/identity.o" \
    -framework Security -framework LocalAuthentication -framework Foundation "$w/deps/prefix/lib/libsodium.a" -o "$b/probe-$v"
  codesign --force -s - --timestamp=none -i io.github.ankidesk.native.keytrial "$b/probe-$v"
done
python3 -Bu - "$b" <<'PY'
import os, secrets, shutil, subprocess as sp, sys, tempfile
from pathlib import Path
bin = Path(sys.argv[1]); tmp = bin.parent
assert __debug__ and (bin/'probe-1').read_bytes() != (bin/'probe-2').read_bytes()
def attempt(root, key, mode, v=1):
    sp.run([bin/f'probe-{v}',mode], cwd=root, input=key, timeout=18, check=True,
           env=dict(os.environ, HOME=str(root), UBSAN_OPTIONS='halt_on_error=1'))
with tempfile.TemporaryDirectory(dir=tmp,prefix='keyguard-test-') as a, \
     tempfile.TemporaryDirectory(dir=tmp,prefix='keyguard-test-') as b:
    primary, missing = Path(a), Path(b)
    for root in (primary,missing):
        (root/'fixture-only').touch()
    password=secrets.token_bytes(32)
    attempt(primary,password,'fresh')
    record=primary/'device.sealed'
    before=record.read_bytes()
    assert b'disposable-test-only' not in before
    for mode in ('read','locked','noninteractive','changed-signature','read'):
        attempt(primary,password,mode,2 if mode=='changed-signature' else 1)
        assert record.read_bytes()==before
    shutil.copy(record,missing/'device.sealed')
    attempt(missing,secrets.token_bytes(32),'missing')
    assert (missing/'device.sealed').read_bytes()==before
    attempt(primary,password,'changed-record')
    assert record.read_bytes()==b'\0'
PY
