#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required}
rtc=$w/deps/rtc/webrtc
third=$rtc/include/third_party
[[ $(head -1 "$rtc/VERSIONS") == WEBRTC_BUILD_VERSION=160.8195.0.1 ]]
clang++ -std=c++20 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
  -I"$third/libaom/source/libaom" -I"$third/dav1d/libdav1d/include" tests/av1_test.cpp \
  "$rtc/lib/libwebrtc.a" -o "$w/bin/test-av1"
"$w/bin/test-av1"
