#!/bin/bash
# Cross-compile the same Qt Quick entry and resource graph as the x64 build.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
python3 -B prepare_arm64.py
sdk="$w/qt/windows-arm64/sdk";qt="$sdk/clangarm64";inc="$qt/include/qt6"
b="$w/build/ui/windows-arm64";out="$w/bin/qt-arm64";mkdir -p "$b"
export ZIG_GLOBAL_CACHE_DIR="$w/zig-cache" ZIG_LOCAL_CACHE_DIR="$w/zig-local"
flags=(-target aarch64-windows-gnu -std=c++20 -Os -DNDEBUG -DQT_NO_DEBUG -Wno-ignored-attributes
       -I"$b" -I"$inc" -I"$inc/QtCore" -I"$inc/QtGui" -I"$inc/QtQml" -I"$inc/QtQuick")
libs=("$qt/lib/"libQt6{Quick,Qml,Gui,Network,Core}.dll.a -lole32 -luuid -lshell32 -luser32 -lgdi32 -ladvapi32 -ldwmapi -lcomctl32)
"$sdk/host/libexec/rcc" --no-compress qt/ui.qrc -o "$b/resources.cpp"
case ${1:-app} in
 app)
  "$sdk/host/libexec/moc" qt/main.cpp -o "$b/ui.moc"
  "$w/deps/ziglang/zig" c++ "${flags[@]}" qt/picker_windows.cpp qt/main.cpp "$b/resources.cpp" "${libs[@]}" -o "$out/AnkiDeskQt.exe";;
 test)
  "$sdk/host/libexec/moc" ../tests/quick_flow.cpp -o "$b/quick_flow.moc"
  "$w/deps/ziglang/zig" c++ "${flags[@]}" -DQT_GUI_LIB ../tests/quick_flow.cpp "$b/resources.cpp" \
    "$qt/lib/libQt6Test.dll.a" "${libs[@]}" -o "$b/quick-arm64.exe"
  "$sdk/host/libexec/moc" qt/main.cpp -o "$b/ui.moc"
  "$w/deps/ziglang/zig" c++ "${flags[@]}" -DQT_GUI_LIB qt/picker_windows.cpp ../tests/account_ui.cpp "$b/resources.cpp" \
    "$qt/lib/libQt6Test.dll.a" "${libs[@]}" -o "$b/account-arm64.exe"
  cp "$qt/bin/Qt6Test.dll" "$b/";;
 *) exit 2;;
esac
# The offline check of the bundled app also needs this SDK-pinned test
# plugin. Keep it in the build area, never in the runtime or installer.
cp "$qt/share/qt6/plugins/platforms/qoffscreen.dll" "$b/"
