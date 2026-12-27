#!/bin/bash
# Cross-compile a static VP8 decoder from the pinned WebM source archive only.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
d=$w/deps
cd "$d"
echo '1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a  libvpx-1.17.0.tar.gz' | shasum -a 256 -c -
[[ ! -e libvpx-1.17.0 && ! -e vpx-win && ! -e vpx-win-prefix ]] || { echo 'Use a fresh dependency area; will not overwrite an existing build.' >&2;exit 2; }
tar -xzf libvpx-1.17.0.tar.gz
mkdir vpx-win; cd vpx-win
CC="$d/cross/cc" CXX="$d/cross/c++" AR="$d/cross/ar" LD="$d/cross/cc" RANLIB="$d/cross/ranlib" \
  ../libvpx-1.17.0/configure --target=generic-gnu --prefix="$d/vpx-win-prefix" --disable-examples \
  --disable-docs --disable-tools --disable-unit-tests --disable-vp9 --disable-vp8-encoder \
  --disable-runtime-cpu-detect --disable-multithread
make -j5
make install
