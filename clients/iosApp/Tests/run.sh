#!/bin/bash
# Usage: run.sh <booted iOS simulator UDID>
set -euo pipefail
cd "$(dirname "$0")/../.."
export JAVA_HOME="${JAVA_HOME:-$(/usr/libexec/java_home -v 25)}"
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
: "${1:?Pass a booted simulator UDID}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rtc=${ANKIDESK_WEBRTC:?Set ANKIDESK_WEBRTC to WebRTC.xcframework (see docs/ios.md)}/ios-arm64_x86_64-simulator
./gradlew -Pankidesk.ios=true -Pankidesk.iosLoopback=true :ui:app:linkDebugFrameworkIosSimulatorArm64
xcrun --sdk iphonesimulator swiftc -target arm64-apple-ios18.0-simulator -sdk "$(xcrun --sdk iphonesimulator --show-sdk-path)" \
    -F ui/app/build/bin/iosSimulatorArm64/debugFramework -F "$rtc" -framework AnkiDeskApp -framework WebRTC \
    -Xlinker -rpath -Xlinker "$rtc" -lsqlite3 -lc++ -D ANKIDESK_LOOPBACK iosApp/AnkiDesk/Media.swift iosApp/Tests/VideoSource.swift iosApp/Tests/main.swift -o "$work/loopback"
xcrun simctl spawn "$1" "$work/loopback" "${@:2}"
