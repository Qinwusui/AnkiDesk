#!/bin/bash
# Compile bytecode with the same Qt build as the application. Keep the source
# resources for a compatible fallback if Qt rejects a prebuilt cache unit.
set -euo pipefail
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?external workspace required}
b=${1:?output directory}
[[ $b == "$w/build/ui/"* && -d $b ]] || exit 2
cache="$w/qt/mac_x64/libexec/qmlcachegen"
files=()
while IFS= read -r name; do files+=("$name"); done < <(sed -n 's@^ *<file>\([A-Za-z]*\.qml\)</file>$@\1@p' qt/ui.qrc)
[[ ${#files[@]} -gt 0 ]] || exit 2
: > "$b/qml-sources.txt"
paths=()
for name in "${files[@]}"; do
  paths+=("/$name")
  printf '%s\n' "$b/${name%.qml}_qml.cpp" >> "$b/qml-sources.txt"
  "$cache" --resource qt/ui.qrc --resource-path "/$name" --only-bytecode -o "$b/${name%.qml}_qml.cpp" "qt/$name"
done
"$cache" --resource-name ankidesk_ui -o "$b/qmlcache_loader.cpp" "${paths[@]}"
