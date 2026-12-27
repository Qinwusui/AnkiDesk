#!/bin/bash
# Prepare Windows build inputs on an Apple Silicon runner, without installing them globally.
set -euo pipefail
w=${ANKIDESK_WORK_DIR:?}
d=$w/deps
export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
python3 -B native/ui/prepare_arm64.py --fetch
bash native/media/build-vp8.sh
cmake -G Ninja -S "$d/curl-8.19.0" -B "$d/curl-win" \
  -DCMAKE_TOOLCHAIN_FILE="$d/cross/toolchain.cmake" -DCMAKE_INSTALL_PREFIX="$d/winprefix" \
  -DCMAKE_BUILD_TYPE=Release -DCURL_USE_OPENSSL=OFF -DCURL_USE_SCHANNEL=ON \
  -DCURL_USE_WIN32_IDN=ON -DCURL_USE_WIN32_CRYPTO=ON -DCURL_DISABLE_WEBSOCKETS=OFF \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_CURL_EXE=OFF -DHTTP_ONLY=OFF \
  -DCURL_USE_LIBPSL=OFF -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DCURL_ZLIB=OFF \
  -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF \
  -DCURL_DISABLE_{DICT,FILE,FTP,GOPHER,IMAP,LDAP,LDAPS,MQTT,POP3,RTSP,SMB,SMTP,TELNET,TFTP,IPFS}=ON
cmake --build "$d/curl-win" --target install --parallel 3
