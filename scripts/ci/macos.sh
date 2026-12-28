#!/bin/bash
# Tests that do not need a pre-provisioned desktop packaging toolchain.
set -euo pipefail
cd "$(dirname "$0")/../.."
: "${ANKIDESK_WORK_DIR:?Use a temporary directory for the test workspace}"
w=$ANKIDESK_WORK_DIR
mkdir -p "$w/bin" "$w/home"
for suite in native_boundary mac_target mac_signing windows_signing desktop_delivery; do
    python3 -B "native/tests/${suite}_test.py"
done
flags=(-std=c++20 -Wall -Wextra -Werror -fobjc-arc -framework AppKit -framework QuartzCore -framework CoreServices)
for suite in login_item_test trackpad_mac viewport_mac; do
    clang++ "${flags[@]}" "native/tests/$suite.mm" -o "$w/bin/$suite"
    HOME="$w/home" "$w/bin/$suite"
done
clang++ -std=c++20 -fobjc-arc -fsyntax-only native/agent/tray_mac.mm
# The proxy layer used by the TURN bridge includes libsodium. Reuse the
# packaging lock file, including its SHA-256, even on test-only PR builds.
python3 -B - "$w" <<'PYTHON'
from pathlib import Path
import json, runpy, sys
helper = runpy.run_path('scripts/ci/desktop-deps.py')
work = Path(sys.argv[1]).resolve()
common = json.loads(helper['LOCK'].read_text())['common']
for name in ('deps/libsodium-1.0.21.tar.gz', 'deps/prefix/include/nlohmann/json.hpp'):
    helper['fetch'](work, name, common[name])
PYTHON
tar -xzf "$w/deps/libsodium-1.0.21.tar.gz" -C "$w/deps"
(
    cd "$w/deps/libsodium-1.0.21"
    ./configure --disable-shared --enable-static > "$w/sodium-configure.log"
    make -j"$(sysctl -n hw.ncpu)" -C src/libsodium > "$w/sodium-build.log"
)
# Test the actual production origin allowlist against a reserved test host.
clang++ -std=c++20 -I"$w/deps/libsodium-1.0.21/src/libsodium/include" native/tests/turn_tls_test.cpp -lcurl -o "$w/bin/turn_tls"
"$w/bin/turn_tls"
# Test CPace mutual proof, capability negotiation (including secure_attention) and account validation.
clang++ -std=c++20 -Wall -Wextra -Werror -I"$w/deps/libsodium-1.0.21/src/libsodium/include" native/tests/control_test.cpp "$w/deps/libsodium-1.0.21/src/libsodium/.libs/libsodium.a" -o "$w/bin/control_test"
"$w/bin/control_test"
clang++ -std=c++20 -Wall -Wextra -Werror -I"$w/deps/libsodium-1.0.21/src/libsodium/include" -I"$w/deps/prefix/include" native/tests/account_test.cpp "$w/deps/libsodium-1.0.21/src/libsodium/.libs/libsodium.a" -o "$w/bin/account_test"
"$w/bin/account_test"

qt=$w/qt/mac_x64
if [[ ! -x $qt/libexec/qmlcachegen ]]; then
    mkdir -p "$qt"
    site=https://download.qt.io/online/qtsdkrepository/mac_x64/desktop/qt6_683/qt6_683/qt.qt6.683.clang_64
    unpack=$(command -v 7zz || command -v 7z)
    fetch() {
        local name="6.8.3-0-202503201723$1-MacOS-MacOS_14-Clang-MacOS-MacOS_14-X86_64-ARM64.7z"
        (
            cd "$qt"
            curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 --max-time 420 -o "$name" "$site/$name"
            printf '%s  %s\n' "$2" "$name" | shasum -a 256 -c -
            "$unpack" x -y "$name" >/dev/null
            rm "$name"
        )
    }
    fetch qtbase c4dfc40f1be702eaa08e08cf87a749c44c55e5eb09e46a7933f18ab4b7ca7ac7
    fetch qtdeclarative 9b499244b4feafc9d5ff7cdb2ed8baf8ddbb7e71f6cd828c57707e37c8327beb
fi
bash native/tests/quick_flow.sh
