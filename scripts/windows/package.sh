#!/bin/bash
# Cross-build the native x64 preview; no Windows host or installed application needed.
set -euo pipefail
umask 077
cd "$(dirname "$0")/../.."
w=${ANKIDESK_WORK_DIR:?use an external workspace}
[[ $# -le 1 ]] || exit 2
out=${1:-$w/delivery/$(date '+%Y%m%d-%H%M%S')/windows}
[[ $out == "$w"/* && ! -e "$out" ]] || { echo 'Use a new external workspace directory.' >&2; exit 2; }
if [[ ${ANKIDESK_WINDOWS_SIGNER+x} ]]; then
  python3 -B native/bench/windows_signing.py preflight
fi
mkdir -p "$out"
stage=$(mktemp -d "$w/tmp/windows-package-XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
native/build.sh windows preview
native/ui/build.sh windows
native/media/build-windows.sh preview
archive=AnkiDesk-Community-Preview-windows-x64.zip
python3 -Bu native/bench/delivery.py "$stage/$archive"
python3 -Bu scripts/windows/verify-package.py "$stage/$archive"
installer=${archive%.zip}.exe
python3 -Bu native/bench/installer.py "$stage/$archive" "$stage/$installer"
(cd "$stage"; shasum -a 256 "$archive" "$installer" >SHA256SUMS; shasum -a 256 -c SHA256SUMS)
mv "$stage/$archive" "$stage/$installer" "$out/"
mv "$stage/SHA256SUMS" "$out/"
(cd "$out"; shasum -a 256 -c SHA256SUMS)
