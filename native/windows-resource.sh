#!/bin/bash
set -euo pipefail
w=${ANKIDESK_WORK_DIR:?external workspace required};d=$w/deps
out=$w/build/preview
[[ $# -eq 2 && $2 == "$out/"*.obj && $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
mkdir -p "$out"
if [[ ! -x "$out/host-rc" || "$d/ziglang/zig" -nt "$out/host-rc" ]];then
  # Use Zig's bundled RC front end with the host linker on macOS. Its default
  # self-hosted link step does not understand the current Apple SDK stubs.
  zig=$d/ziglang
  res=$zig/lib/compiler
  "$zig/zig" build-obj -OReleaseFast -lc -fcompiler-rt --dep aro \
    -Mroot="$res/resinator/main.zig" -Maro="$res/aro/aro.zig" -femit-bin="$out/rc.o"
  clang "$out/rc.o" -o "$out/host-rc"
fi
"$out/host-rc" rc /:target x86_64 "$1" "$2"
