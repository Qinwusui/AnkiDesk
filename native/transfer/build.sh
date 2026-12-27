#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required};d=$w/deps
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
case ${1:-mac} in
mac)
 clang++ -std=c++20 -Os -Wall -Wextra -Werror -I"$d/prefix/include" tests/file_fixture.cpp "$d/prefix/lib/libsodium.a" -o "$w/bin/FileFixture";;
windows)
 export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
 "$d/cross/c++" -std=c++20 -DSODIUM_STATIC -Os -Wall -Wextra -I"$d/libsodium-win64/include" tests/file_fixture.cpp "$d/libsodium-win64/lib/libsodium.a" -lbcrypt -ladvapi32 -o "$w/bin/FileFixture.exe";;
*) exit 2;;
esac
