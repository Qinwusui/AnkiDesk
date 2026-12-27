#!/bin/bash
set -euo pipefail
export JAVA_HOME="${JAVA_HOME:-$(/usr/libexec/java_home -v 25)}"
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
cd "$SRCROOT/.."
rtc="${ANKIDESK_WEBRTC:?Set ANKIDESK_WEBRTC to WebRTC.xcframework (see docs/ios.md)}"
case "$PLATFORM_NAME" in
  iphoneos) slice=ios-arm64; sha=b76030864429e4b2a26913d811ab10c1d1af8eadeaf52e573f84342df93d15d4 ;;
  iphonesimulator) slice=ios-arm64_x86_64-simulator; sha=99ad1cdd5dfbc79b18d4bef26f65e41b829834274c0cb4ad01a894fc895b83db ;;
  *) echo "error: Unsupported platform: $PLATFORM_NAME"; exit 1 ;;
esac
src="$rtc/$slice/WebRTC.framework"
if [[ ! -f "$src/WebRTC" || "$(shasum -a 256 "$src/WebRTC" | cut -d' ' -f1)" != "$sha" ]]; then
  echo "error: Missing or mismatched WebRTC 150.7871.08 at $src. See docs/ios.md."
  exit 1
fi
./gradlew --console=plain -Pankidesk.ios=true :ui:app:embedAndSignAppleFrameworkForXcode
# Use the selected slice for Swift imports and embed only runtime files in the app.
mkdir -p "$BUILT_PRODUCTS_DIR/RTC" "$TARGET_BUILD_DIR/$FRAMEWORKS_FOLDER_PATH"
ln -sfn "$src" "$BUILT_PRODUCTS_DIR/RTC/WebRTC.framework"
dest="$TARGET_BUILD_DIR/$FRAMEWORKS_FOLDER_PATH/WebRTC.framework"
rsync -a --delete --exclude Headers --exclude Modules "$src/" "$dest/"
if [[ -n "${EXPANDED_CODE_SIGN_IDENTITY:-}" && "${CODE_SIGNING_ALLOWED:-}" != NO ]]; then
  codesign --force --sign "$EXPANDED_CODE_SIGN_IDENTITY" --timestamp=none "$dest"
fi
if [[ "$ACTION" == install && -d "$rtc/$slice/dSYMs/WebRTC.framework.dSYM" ]]; then
  ditto "$rtc/$slice/dSYMs/WebRTC.framework.dSYM" "$DWARF_DSYM_FOLDER_PATH/WebRTC.framework.dSYM"
fi
