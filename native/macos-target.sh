# Sourced only on the macOS build branches. Do not inherit a newer host SDK's
# default deployment floor. Static inputs are built separately on this volume.
mac_native=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
MACOSX_DEPLOYMENT_TARGET=$(cat "$mac_native/macos-minimum.txt")
[[ $MACOSX_DEPLOYMENT_TARGET =~ ^[1-9][0-9]+\.[0-9]+$ ]] || exit 2
export MACOSX_DEPLOYMENT_TARGET
mac_flags=(-arch arm64 "-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET" -Werror=unguarded-availability-new -Wl,-fatal_warnings,-S)
mac_runtime() {
  python3 -B "$mac_native/bench/mac_runtime.py"
}
