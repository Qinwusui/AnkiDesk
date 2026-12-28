#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required};d=$w/deps
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
./build-rtc.sh win
dc=$w/rtc/source; out=$w/bin/transfer
mkdir -p "$out/licenses"
cp "$dc/LICENSE" "$out/licenses/libdatachannel.txt"
cp "$w/rtc/openssl-3.5.10/LICENSE.txt" "$out/licenses/OpenSSL.txt"
for component in libjuice libsrtp plog;do cp "$dc/deps/$component/LICENSE" "$out/licenses/$component.txt";done
cp "$dc/deps/usrsctp/LICENSE.md" "$out/licenses/usrsctp.txt"
cp datachannel-ice.patch "$out/licenses/datachannel-ice.patch"
cp datachannel-source.txt "$out/licenses/datachannel-source.txt"
cp "$d/libsodium-1.0.21/LICENSE" "$out/licenses/libsodium.txt"
cp "$d/curl-8.19.0/COPYING" "$out/licenses/curl.txt"
source ../endpoint-flags.sh
flags=(-std=c++20 ${endpoint_flags[@]+"${endpoint_flags[@]}"} -Os -Wall -Wextra -DSODIUM_STATIC -I"$d/libsodium-win64/include" -I"$d/prefix/include" -I"$dc/include")
libs=("$w/rtc/win/libdatachannel.dll.a" "$d/libsodium-win64/lib/libsodium.a" -lbcrypt -ladvapi32)
flags+=(-DCURL_STATICLIB -I"$d/winprefix/include")
libs+=(-lwindowscodecs -lole32 -luuid "$d/winprefix/lib/libcurl.a" -lcrypt32 -lsecur32 -lws2_32 -liphlpapi)
video=$out
hostAssets=()
case ${1:-all} in
    all|viewer|host) flags+=(-DAD_PATTERN_ONLY=1 -DAD_TEST_ORIGIN=1);;
    preview) video=$w/build/preview;mkdir -p "$video";;
    *) exit 2;;
esac
if [[ ${1:-all} != viewer && ${1:-all} != host ]]; then
  "$d/cross/c++" "${flags[@]}" transfer_windows.cpp "${libs[@]}" -o "$video/AnkiDeskTransfer.exe"
fi
if [[ ${1:-all} != preview ]];then flags+=(-DAD_CLIPBOARD_IMAGE_TEST=1);fi
if [[ ${1:-all} != viewer ]]; then
  python3 -B build-screen-codec.py
  screen=$w/build/screen-arm64
  cp "$screen/LICENSE" "$out/licenses/openh264.txt"
  cp openh264-source.txt "$out/licenses/"
  "$d/ziglang/zig" c++ -target aarch64-windows-gnu -std=c++20 -O3 -Wall -Wextra -I"$screen" encode_arm64.cpp \
    "$screen"/lib{encoder,processing,common}.a -luser32 -lmfplat -lole32 -luuid -ld3d11 -ldxgi -o "$video/AnkiDeskEncodeArm64.exe"
  "$d/cross/c++" "${flags[@]}" -O3 host_windows.cpp ${hostAssets[@]+"${hostAssets[@]}"} "${libs[@]}" -lmfplat -lole32 -luuid -ld3d11 -ldxgi -luser32 -lgdi32 -ldwmapi -lwtsapi32 -o "$video/AnkiDeskHost.exe"
fi
if [[ ${1:-all} != host ]]; then
  decodeFlags=()
  if [[ ${1:-all} != preview ]];then decodeFlags+=(-DAD_PATTERN_ONLY=1);fi
  "$d/ziglang/zig" c++ -target aarch64-windows-gnu -std=c++20 -Os -Wall -Wextra ${decodeFlags[@]+"${decodeFlags[@]}"} decode_arm64.cpp -lmfplat -lole32 -luuid -ld3d11 -ldxgi -o "$video/AnkiDeskDecodeArm64.exe"
  cp "$d/libvpx-1.17.0/LICENSE" "$out/licenses/libvpx.txt"
  cp "$d/libvpx-1.17.0/PATENTS" "$out/licenses/libvpx-patents.txt"
  "$d/cross/c++" "${flags[@]}" -I"$d/vpx-win-prefix/include" viewer_windows.cpp "$d/vpx-win-prefix/lib/libvpx.a" "${libs[@]}" -lmfplat -lole32 -luuid -ld3d11 -ldxgi -ld3dcompiler_47 -ldcomp -luser32 -lgdi32 -ldwmapi -lshell32 -lcomctl32 -o "$video/AnkiDeskViewer.exe"
fi
# A preview build must not replace the runtime of a staged lab worker. Keep
# the linked DLL beside its own Host/Viewer/Transfer binaries in both layouts.
cp "$w/rtc/win/datachannel.dll" "$video/"
