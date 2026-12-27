#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
rtc=$w/deps/rtc/webrtc; inc=$rtc/include/sdk/objc
[[ $(head -1 "$rtc/VERSIONS") == WEBRTC_BUILD_VERSION=160.8195.0.1 ]] || exit 1
out=$w/bin;mkdir -p "$out"
source ../macos-target.sh
runtime=$(mac_runtime)
python3 -B ../bench/mac_target.py --rtc "$rtc/lib/libwebrtc.a"
case ${1:-video} in
cross-displays)
 dc=$w/rtc
 # Keep libwebrtc.a before libdatachannel. Otherwise the native object
 # binds to the other stack's SRTP initialization and video stays disabled.
 extra=(-ldatachannel)
 source=loopback.mm;target=CrossDisplayProbe;flags=(-DAD_DISPLAY_PROBE=1 -DAD_CROSS_PROBE=1 -I"$w/deps/prefix/include" "$runtime/lib/libsodium.a" -I"$dc/source/include" -L"$dc/mac" -Wl,-rpath,"$dc/mac");;
displays) source=loopback.mm;target=DisplayProbe;flags=(-DAD_DISPLAY_PROBE=1 -I"$w/deps/prefix/include" "$runtime/lib/libsodium.a");;
video) source=loopback.mm; target=RTCProbe; flags=(-fno-exceptions -fno-rtti);;
file) source=file_channel.mm; target=FileChannel; flags=(-I"$w/deps/prefix/include" "$runtime/lib/libsodium.a");;
worker|worker-preview)
 source=transfer_main.mm; target=AnkiDeskTransfer; flags=(-I"$w/deps/prefix/include" "$runtime/lib/libsodium.a")
 if [[ $1 == worker ]];then
  flags+=(-DAD_TEST_ORIGIN=1 -lcurl)
 else out=$w/build/preview;mkdir -p "$out";fi;;
share-picker-test)
 source=../tests/share_picker_mac.mm;target=SharePickerTest;flags=(-Wall -Werror);;
desktop-lab|desktop-preview|orientation)
 source=desktop_mac.mm;target=AnkiDeskViewer;flags=(-DAD_DESKTOP_AV1=1 -I"$rtc/include/third_party/libaom/source/libaom" -I"$w/deps/prefix/include" "$runtime/lib/libsodium.a")
 if [[ $1 == desktop-preview ]];then
   out=$w/build/preview;mkdir -p "$out"
 else
   flags+=(-DAD_PATTERN_ONLY=1 -DAD_TEST_ORIGIN=1 -lcurl)
   if [[ $1 == desktop-lab ]];then flags+=(-DAD_CLIPBOARD_IMAGE_TEST=1);fi
   if [[ $1 == orientation ]];then source=../tests/orientation_mac.mm;target=OrientationProbe;fi
 fi;;
*) exit 2;;
esac
source ../endpoint-flags.sh
clang++ "${mac_flags[@]}" ${endpoint_flags[@]+"${endpoint_flags[@]}"} -I"$runtime/include" -std=c++20 -Os -Wl,-dead_strip,-ObjC "${flags[@]}" -fobjc-arc -I"$rtc/include" -I"$inc/base" -I"$inc/api/peerconnection" -I"$inc/api/video_frame_buffer" -I"$inc/components/video_codec" -I"$inc/components/renderer/metal" \
  "$source" "$rtc/lib/libwebrtc.a" -framework IOSurface -framework AppKit -framework AVFoundation -framework CoreAudio -framework CoreMedia -framework CoreVideo -framework CoreGraphics -framework ImageIO -framework CoreFoundation -framework VideoToolbox -framework AudioToolbox -framework Metal -framework MetalKit -framework QuartzCore -framework IOKit -framework SystemConfiguration -framework Security -framework Network -framework Accelerate -framework Foundation -framework ScreenCaptureKit -framework ApplicationServices -lz ${extra[@]+"${extra[@]}"} -o "$out/$target"
if [[ $target == AnkiDeskViewer ]];then cp "$out/$target" "$out/AnkiDeskHost"; fi
