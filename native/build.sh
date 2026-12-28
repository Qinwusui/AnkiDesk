#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077
w=${ANKIDESK_WORK_DIR:?run from external workspace};d=$w/deps
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
source ./endpoint-flags.sh
common=(-std=c++20 ${endpoint_flags[@]+"${endpoint_flags[@]}"} -DCURL_STATICLIB -DSODIUM_STATIC -Wall -Wextra -Iagent -Os)
case ${2:-lab} in
lab) common+=(-DAD_TEST_ORIGIN=1);out=$w/bin;;
preview) out=$w/build/preview;;
*) echo 'Use lab or preview. Release builds require the full acceptance gate.' >&2;exit 2;;
esac
mkdir -p "$out" "$w/build"
sources=(agent/main.cpp agent/files.cpp agent/desktop.cpp agent/transport.cpp agent/proxy.cpp agent/identity.cpp agent/child.cpp agent/frontend.cpp agent/profile.cpp)
if [[ ${2:-lab} == lab ]];then sources+=(agent/upgrade.cpp);fi
case ${1:-mac} in
mac)
 source ./macos-target.sh
 runtime=$(mac_runtime)
 clang++ "${mac_flags[@]}" "${common[@]}" -I"$runtime/include" -I"$d/prefix/include" "${sources[@]}" agent/proxy_mac.mm agent/tray_mac.mm agent/key_mac.mm -fobjc-arc -framework Security -framework ServiceManagement -framework LocalAuthentication -framework AppKit -framework CoreServices -framework SystemConfiguration -framework CFNetwork -framework CoreFoundation "$runtime/lib/libcurl.a" "$runtime/lib/libsodium.a" "$runtime/lib/libssl.a" "$runtime/lib/libcrypto.a" -o "$out/AnkiDeskAgent"
 ;;
windows)
 export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
 if [[ ${2:-lab} == preview ]];then
  bash windows-resource.sh ../scripts/windows/native.rc "$out/ankidesk.obj"
  common+=(-Wl,--subsystem,windows "$out/ankidesk.obj")
 fi
 "$d/cross/c++" "${common[@]}" -I"$d/winprefix/include" -I"$d/libsodium-win64/include" -I"$d/prefix/include" "${sources[@]}" agent/proxy_windows.cpp agent/tray_windows.cpp agent/service_windows.cpp "$d/winprefix/lib/libcurl.a" "$d/libsodium-win64/lib/libsodium.a" -lbcrypt -ladvapi32 -lcrypt32 -lsecur32 -lwinhttp -lws2_32 -liphlpapi -lpsapi -lshell32 -luser32 -lgdi32 -ldwmapi -lole32 -luuid -lwtsapi32 -luserenv -o "$out/AnkiDeskAgent.exe"
 ;;
*) exit 2;;
esac
