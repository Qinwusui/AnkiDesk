#!/bin/bash
# Build the offscreen sign-in fixture separately from the application and preview bundle.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]] || exit 1
b=$w/build/ui/account;qt=$w/qt/mac_x64;mkdir -p "$b"
"$qt/libexec/moc" ui/qt/main.cpp -o "$b/ui.moc"
"$qt/libexec/rcc" --no-compress ui/qt/ui.qrc -o "$b/resources.cpp"
ui/compile-qml.sh "$b"
clang++ -std=c++20 -Os -DQT_GUI_LIB -include arm_acle.h -I"$qt/include" -I"$b" -F"$qt/lib" -Wl,-rpath,"$qt/lib" \
    tests/account_ui.cpp -fobjc-arc ui/qt/picker_mac.mm "$b/resources.cpp" "@$b/qml-sources.txt" "$b/qmlcache_loader.cpp" \
    -framework AppKit -framework QtCore -framework QtGui -framework QtQml -framework QtQuick -framework QtNetwork -framework QtTest -o "$b/test-account-ui"
