#!/bin/bash
# Never upload an interop build, a signed private build or a debug APK as a release candidate.
set -euo pipefail
cd "$(dirname "$0")/../.."
tools=${ANDROID_HOME:?}/build-tools/36.0.0
apk=clients/app/android/build/outputs/apk/candidate/android-candidate-unsigned.apk
metadata=$("$tools/aapt" dump badging "$apk")
grep -q "^package: name='io.github.ankidesk' " <<<"$metadata"
grep -Fqx "application-label:'AnkiDesk'" <<<"$metadata"
grep -qx "native-code: 'arm64-v8a'" <<<"$metadata"
if grep -q 'application-debuggable' <<<"$metadata"; then exit 1; fi
manifest=$("$tools/aapt" dump xmltree "$apk" AndroidManifest.xml)
if grep -Eq 'FileInteropActivity|CaptureLoopbackActivity' <<<"$manifest"; then exit 1; fi
if "$tools/apksigner" verify "$apk" >/dev/null 2>&1; then exit 1; fi
"$tools/zipalign" -c -P 16 4 "$apk"
grep -Fqx 'const val DEFAULT_SERVER_URL = "https://example.invalid:8443"' clients/core/data/build/generated/endpoint/commonMain/Endpoint.kt
mkdir -p dist
cp "$apk" dist/ankidesk-android-arm64-unsigned.apk
