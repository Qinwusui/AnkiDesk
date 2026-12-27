#!/bin/bash
# All derived sources, cryptography, object files and test libraries belong
# to the selected external build area. Never patch an SDK or the shared cache.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") && ! -L "$w/rtc" ]] || exit 1
case ${1:-} in mac|win) ;; *) exit 2;; esac
if [[ -n ${ANDROID_HOME:-} && -x $ANDROID_HOME/cmake/3.31.6/bin/cmake ]]; then
  export PATH="$ANDROID_HOME/cmake/3.31.6/bin:$PATH"
fi
export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
r=$w/rtc
mkdir -p "$r"
python3 -B prepare_rtc.py "$1"
if [[ $1 == win ]];then
  s=$r/openssl-3.5.10
  (
    cd "$s"
    export CC="$w/deps/cross/cc" AR="$w/deps/cross/ar" RANLIB="$w/deps/cross/ranlib" RC="$w/deps/cross/rc"
    if [[ ! -f Makefile ]];then
      perl Configure mingw64 no-shared no-tests no-asm no-apps no-dso no-module no-engine no-autoload-config \
        no-legacy no-ssl3 no-comp no-docs --prefix=/AnkiDesk-ssl --openssldir=/AnkiDesk-ssl --libdir=lib
    fi
    make -s -j3 build_libs
  )
  flags=(-DCMAKE_TOOLCHAIN_FILE="$w/deps/cross/toolchain.cmake" -DOPENSSL_ROOT_DIR="$s"
    -DOPENSSL_INCLUDE_DIR="$s/include" -DOPENSSL_USE_STATIC_LIBS=ON
    -DSSL_EAY:FILEPATH="$s/libssl.a" -DLIB_EAY:FILEPATH="$s/libcrypto.a"
    -DOPENSSL_SSL_LIBRARY="$s/libssl.a" -DOPENSSL_CRYPTO_LIBRARY="$s/libcrypto.a"
    -DCMAKE_CXX_FLAGS=-O2 -DCMAKE_C_FLAGS=-UNOMINMAX
    -DCMAKE_SHARED_LINKER_FLAGS="-lcrypt32 -lws2_32 -lbcrypt -liphlpapi -ladvapi32 -luser32 -lgdi32 -s")
else
  flags=(-DOPENSSL_ROOT_DIR=/opt/homebrew/opt/openssl@4)
fi
cmake -G Ninja -S "$r/source" -B "$r/$1" -DCMAKE_BUILD_TYPE=Release -DNO_WEBSOCKET=ON -DNO_TESTS=ON \
  -DNO_EXAMPLES=ON -DUSE_NICE=OFF -DBUILD_SHARED_LIBS=ON -DBUILD_SHARED_DEPS_LIBS=OFF "${flags[@]}"
if [[ $1 == win ]];then
  for lib in libssl.a libcrypto.a;do
    grep -Fq "$s/$lib" "$r/win/build.ninja" || { echo "Missing pinned $lib in Windows link"; exit 1; }
  done
fi
cmake --build "$r/$1" --target datachannel -j3
