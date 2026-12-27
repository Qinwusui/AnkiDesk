#!/bin/bash
# Apple Silicon native preview or Developer ID candidate.
set -euo pipefail
umask 077
cd "$(dirname "$0")/../.."
w=${ANKIDESK_WORK_DIR:?use an external workspace}
[[ $# -le 1 ]] || exit 2
out=${1:-$w/delivery/$(date '+%Y%m%d-%H%M%S')/macos}
[[ $out == "$w"/* && ! -e "$out" ]] || { echo 'Use a new external workspace directory.' >&2; exit 2; }
sign_args=()
team=""
notary_profile=${ANKIDESK_MAC_NOTARY_PROFILE-}
if [[ ${ANKIDESK_MAC_SIGN_IDENTITY+x} ]]; then
  team=$(python3 -B native/bench/mac_signing.py identity "$ANKIDESK_MAC_SIGN_IDENTITY")
  sign_args=(--sign-identity "$ANKIDESK_MAC_SIGN_IDENTITY")
fi
if [[ ${ANKIDESK_MAC_NOTARY_PROFILE+x} && ( -z "$team" || ! "$notary_profile" =~ [^[:space:]] ) ]]; then
  echo 'Notarization requires a Developer ID identity and a nonempty Keychain profile.' >&2
  exit 2
fi
mkdir -p "$out"
native/build.sh mac preview
native/ui/build.sh mac
native/media/build-mac.sh worker-preview
native/media/build-mac.sh desktop-preview
python3 -Bu native/bench/mac_bundle.py "$out" ${sign_args[@]+"${sign_args[@]}"}
app="$out/AnkiDesk Community Preview.app"
python3 -Bu native/bench/preview_check.py "$app"
archive=AnkiDesk-Community-Preview-macos-arm64.zip
image=${archive%.zip}.dmg
stage=$(mktemp -d "$w/tmp/dmg-XXXXXXXX")
mounted=""
cleanup() {
  if [[ -n "$mounted" ]]; then hdiutil detach "$mounted" || return; fi
  rm -rf -- "$stage"
}
trap cleanup EXIT
if [[ -n "$notary_profile" ]]; then
  /usr/bin/ditto -c -k --keepParent "$app" "$stage/notary-app.zip"
  python3 -B native/bench/mac_signing.py notarize "$notary_profile" "$stage/notary-app.zip" "$app"
  python3 -B native/bench/mac_signing.py verify "$team" "$app"
  rm -- "$stage/notary-app.zip"
fi
mkdir "$stage/contents"
/usr/bin/ditto "$app" "$stage/contents/${app##*/}"
# A separate, interactive program. The client ZIP has no updater or network
# feed, and neither the helper nor the client starts the other automatically.
assistant="Upgrade AnkiDesk.app"
python3 -Bu native/bench/mac_upgrade.py "$app" "$stage/contents/$assistant" ${sign_args[@]+"${sign_args[@]}"}
ln -s /Applications "$stage/contents/Applications"
hdiutil create -quiet -format UDZO -volname 'AnkiDesk Community Preview' -srcfolder "$stage/contents" "$stage/$image"
if [[ -n "$team" ]]; then
  python3 -B native/bench/mac_signing.py sign-image "$ANKIDESK_MAC_SIGN_IDENTITY" "$stage/$image"
  if [[ -n "$notary_profile" ]]; then
    python3 -B native/bench/mac_signing.py notarize "$notary_profile" "$stage/$image" "$stage/$image"
    python3 -B native/bench/mac_signing.py verify "$team" "$stage/$image"
  fi
fi
hdiutil verify -quiet "$stage/$image"
# Mount under /Volumes: recent macOS refuses a custom mount point inside an external image.
hdiutil attach -readonly -nobrowse -plist "$stage/$image" >"$stage/volume.plist"
mounted=$(python3 -B - "$stage/volume.plist" <<'PYTHON'
import plistlib, sys
with open(sys.argv[1], 'rb') as f:
    volume, = [entry['mount-point'] for entry in plistlib.load(f)['system-entities'] if 'mount-point' in entry]
print(volume)
PYTHON
)
[[ $(readlink "$mounted/Applications") == /Applications ]]
codesign --verify --deep --strict "$mounted/$assistant"
python3 -B native/bench/mac_target.py --helper "$mounted/$assistant"
"$mounted/$assistant/Contents/MacOS/AnkiDeskUpgrade" --verify-payload
if [[ -n "$team" ]]; then
  python3 -B native/bench/mac_signing.py verify "$team" "$mounted/$assistant" --helper
  python3 -B native/bench/mac_signing.py verify "$team" "$mounted/${app##*/}"
  if [[ -n "$notary_profile" ]]; then
    python3 -B native/bench/mac_signing.py validate-ticket "$mounted/${app##*/}"
  fi
fi
python3 -Bu native/bench/preview_check.py "$mounted/${app##*/}"
hdiutil detach -quiet "$mounted"
mounted=""
if [[ -n "$team" ]]; then
  /usr/bin/ditto -c -k --keepParent "$app" "$stage/$archive"
else
  /usr/bin/ditto -c -k --keepParent --norsrc "$app" "$stage/$archive"
fi
zip_app="$stage/unpacked/${app##*/}"
/usr/bin/ditto -x -k "$stage/$archive" "$stage/unpacked"
python3 -Bu native/bench/preview_check.py "$zip_app"
if [[ -n "$team" ]]; then
  python3 -B native/bench/mac_signing.py verify "$team" "$zip_app"
  if [[ -n "$notary_profile" ]]; then
    python3 -B native/bench/mac_signing.py validate-ticket "$zip_app"
  fi
fi
PYTHONPATH=native/bench python3 -B - "$app" "$zip_app" <<'PYTHON'
from pathlib import Path
import sys
from mac_upgrade import fingerprint

if fingerprint(Path(sys.argv[1])) != fingerprint(Path(sys.argv[2])):
    raise SystemExit('ZIP application fingerprint differs from the staged payload')
PYTHON
(cd "$stage";shasum -a 256 "$archive" "$image" >SHA256SUMS;shasum -a 256 -c SHA256SUMS)
mv "$stage/$archive" "$stage/$image" "$out/"
mv "$stage/SHA256SUMS" "$out/"
(cd "$out";shasum -a 256 -c SHA256SUMS)
