#!/bin/bash
# Run from any directory. Upload only after a fresh signed archive succeeds.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
mode=${1:-archive}
case "$mode" in
    check|archive|upload) ;;
    *) echo 'Usage: testflight.sh [check|archive|upload]' >&2; exit 2 ;;
esac
out=${ANKIDESK_IOS_OUTPUT:-$HOME/Library/Developer/Xcode/Archives/AnkiDesk}
mkdir -p "$out"
run=$(mktemp -d "$out/$(date +%Y%m%d-%H%M%S)-$mode.XXXXXX")
archive="$run/AnkiDesk.xcarchive"
echo "Output: $run"
args=(-project AnkiDesk.xcodeproj -scheme AnkiDesk -configuration Release -destination 'generic/platform=iOS' -archivePath "$archive")
if [[ "$mode" == check ]]; then
    xcodebuild "${args[@]}" CODE_SIGNING_ALLOWED=NO archive
    echo 'Unsigned archive only; not installable or uploaded.'
    exit 0
fi
sign=(-allowProvisioningUpdates)
if [[ -n "${ASC_KEY_PATH:-}" ]]; then
    sign+=(-authenticationKeyPath "$ASC_KEY_PATH" -authenticationKeyID "${ASC_KEY_ID:?}" -authenticationKeyIssuerID "${ASC_ISSUER_ID:?}")
fi
xcodebuild "${args[@]}" "${sign[@]}" archive
app="$archive/Products/Applications/AnkiDesk.app"
[[ $(plutil -extract CFBundleIdentifier raw "$app/Info.plist") == io.github.ankidesk ]]
codesign --verify --strict --deep "$app"
if [[ "$mode" == upload ]]; then
    xcodebuild -exportArchive -archivePath "$archive" -exportPath "$run/export" \
        -exportOptionsPlist ExportOptions.plist "${sign[@]}"
fi
