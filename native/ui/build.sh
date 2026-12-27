#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required};bin=$w/bin;mac=$w/qt/mac_x64
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
mkdir -p "$bin" "$w/build/ui"
case ${1:-mac} in
mac|windows)
 b=$w/build/ui/$1;mkdir -p "$b"
 "$mac/libexec/moc" -o "$b/ui.moc" qt/main.cpp
 "$mac/libexec/rcc" --no-compress qt/ui.qrc -o "$b/resources.cpp"
 src=(-std=c++20 -Os -DNDEBUG -DQT_NO_DEBUG -I"$b" qt/main.cpp "$b/resources.cpp")
 if [[ $1 == mac ]];then
  source ../macos-target.sh
  ./compile-qml.sh "$b"
  src+=("@$b/qml-sources.txt" "$b/qmlcache_loader.cpp")
  clang++ "${mac_flags[@]}" -fobjc-arc qt/picker_mac.mm -framework AppKit -include arm_acle.h -I"$mac/include" "${src[@]}" -F"$mac/lib" -Wl,-rpath,"$mac/lib" -framework QtCore -framework QtGui -framework QtQml -framework QtQuick -framework QtNetwork -o "$bin/AnkiDeskQt"
  printf '[Paths]\nPrefix=../qt/mac_x64\n' > "$bin/qt.conf"
 else
  export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
  qt=$w/qt/windows_x86;out=$bin/qt;mkdir -p "$out"
  "$w/deps/cross/c++" -Wno-ignored-attributes qt/picker_windows.cpp "${src[@]}" -I"$qt/include" -I"$qt/include/QtCore" -I"$qt/include/QtGui" -I"$qt/include/QtQml" -I"$qt/include/QtQuick" -L"$qt/lib" -lQt6Quick -lQt6Qml -lQt6Gui -lQt6Network -lQt6Core -lole32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32 -ldwmapi -lcomctl32 -o "$out/AnkiDeskQt.exe"
  cp "$qt/"{libc++,libunwind,opengl32sw,d3dcompiler_47}.dll "$out/"
  for lib in Core Gui Network Qml QmlMeta QmlModels QmlWorkerScript Quick OpenGL; do cp "$qt/bin/Qt6$lib.dll" "$out/";done
  mkdir -p "$out/plugins/platforms"
  cp "$qt/plugins/platforms/qwindows.dll" "$out/plugins/platforms/"
  mkdir -p "$out/qml/QML"; cp "$qt/qml/QML/qmldir" "$out/qml/QML/"
  for sub in QtQuick QtQuick/Window QtQml QtQml/Models QtQml/WorkerScript;do
   mkdir -p "$out/qml/$sub";cp "$qt/qml/$sub/"{qmldir,*.dll} "$out/qml/$sub/"
  done
  printf '[Paths]\nPrefix=.\n' > "$out/qt.conf"
  ./build-windows-arm64.sh
 fi;;
*) exit 2;;
esac
