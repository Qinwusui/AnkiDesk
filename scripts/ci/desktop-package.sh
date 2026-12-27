#!/bin/bash
# Build from the committed public sources. Keep the SDK and all compiler output off the home volume.
set -euo pipefail
umask 077
case ${1:-} in
  macos)   stem=AnkiDesk-macos-arm64; installer=dmg ;;
  windows) stem=AnkiDesk-windows-x64; installer=exe ;;
  *) echo 'Expected macos or windows' >&2; exit 2 ;;
esac
[[ $(uname -sm) == 'Darwin arm64' ]] || exit 1
cd "$(dirname "$0")/../.."
dist=$PWD/dist/$1
mkdir -p "$dist"
base=$(mktemp -d "${RUNNER_TEMP:?}/ankidesk.XXXXXXXX")
volume="AnkiBuild-${base##*.}"
mount=''
cleanup() {
  if [[ -n $mount ]]; then
    hdiutil detach -quiet "$mount" || hdiutil detach -quiet -force "$mount" || return 1
  fi
  rm -rf -- "$base"
}
trap cleanup EXIT
hdiutil create -quiet -type SPARSE -fs APFS -size 18g -volname "$volume" "$base/build.sparseimage"
hdiutil attach -nobrowse -plist "$base/build.sparseimage" > "$base/volume.plist"
mount=$(python3 - "$base/volume.plist" <<'PY'
import plistlib, sys
with open(sys.argv[1], 'rb') as f:
    point, = [v['mount-point'] for v in plistlib.load(f)['system-entities'] if 'mount-point' in v]
print(point)
PY
)
[[ $mount == "/Volumes/$volume" ]] || exit 1
(
  unset ANKIDESK_BUILD_HOST ANKIDESK_BUILD_PORT ANKIDESK_WINDOWS_SIGNER ANKIDESK_MAC_SIGN_IDENTITY ANKIDESK_MAC_NOTARY_PROFILE
  export ANKIDESK_WORK_DIR="$mount/work" TMPDIR="$mount/work/tmp/" CMAKE_BUILD_DIR="$mount/work/build"
  export PYTHONDONTWRITEBYTECODE=1 CLANG_MODULE_CACHE_PATH="$mount/work/clang-modules"
  mkdir -p "$mount/src" "$TMPDIR"
  git archive HEAD native scripts/ci scripts/macos scripts/windows | /usr/bin/tar -x -C "$mount/src"
  cd "$mount/src"
  echo '::group::Check and prepare desktop SDKs'
  python3 -B scripts/ci/desktop-deps.py "$1"
  if [[ $1 == macos ]]; then
    python3 -B native/bench/mac_runtime.py --build
  else
    bash scripts/ci/windows-deps.sh
  fi
  echo '::endgroup::'
  bash "scripts/$1/package.sh" "$ANKIDESK_WORK_DIR/out"
  cd "$ANKIDESK_WORK_DIR/out"
  shasum -a 256 -c SHA256SUMS
  for file in "$stem.zip" "$stem.$installer"; do
    [[ -s $file && ! -L $file ]] || exit 1
    cp "$file" "$dist/"
  done
  shasum -a 256 "$stem.zip" "$stem.$installer" > "$dist/SHA256SUMS"
)
(cd "$dist" && shasum -a 256 -c SHA256SUMS)
