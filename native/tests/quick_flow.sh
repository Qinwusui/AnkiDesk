#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required}
b=$w/build/ui/test;qt=$w/qt/mac_x64;mkdir -p "$b"
"$qt/libexec/moc" tests/quick_flow.cpp -o "$b/quick_flow.moc"
"$qt/libexec/rcc" --no-compress ui/qt/ui.qrc -o "$b/resources.cpp"
ui/compile-qml.sh "$b"
clang++ -std=c++20 -DQT_GUI_LIB -include arm_acle.h -I"$qt/include" -I"$b" -F"$qt/lib" -Wl,-rpath,"$qt/lib" tests/quick_flow.cpp "$b/resources.cpp" "@$b/qml-sources.txt" "$b/qmlcache_loader.cpp" -framework QtCore -framework QtGui -framework QtQml -framework QtQuick -framework QtNetwork -framework QtTest -o "$b/test-quick"
printf '[Paths]\nPrefix=%s\n' "$qt" > "$b/qt.conf"
HOME="$b" QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QML_DISABLE_DISK_CACHE=1 "$b/test-quick"
