#!/bin/bash
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required};d=$w/deps
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]]
source ./macos-target.sh
runtime=$(mac_runtime)
clang++ "${mac_flags[@]}" -I"$runtime/include" -std=c++20 -DCURL_STATICLIB -DSODIUM_STATIC -DAD_TEST_ORIGIN=1 -Wall -Wextra -Werror -Iagent -I"$d/prefix/include" \
  tests/keychain_flow.cpp agent/{files,desktop,transport,identity,child,frontend,profile,upgrade}.cpp \
  -framework CoreFoundation -framework SystemConfiguration -framework AppKit -framework CoreServices \
  "$runtime/lib/libcurl.a" "$runtime/lib/libsodium.a" "$runtime/lib/libssl.a" "$runtime/lib/libcrypto.a" \
  -o "$w/bin/test-keychain-flow"
python3 -Bu bench/keychain_flow.py
