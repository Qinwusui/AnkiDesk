#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?launch via external workspace}
python3 -B tests/check_native.py
python3 -B tests/native_boundary_test.py
bash tests/keychain_mac.sh
tests/av1_test.sh
python3 -B tests/mac_target_test.py
bash tests/mac_child.sh
media/build-mac.sh share-picker-test
"$w/bin/SharePickerTest"
clang++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined tests/window_requests_test.cpp -o "$w/bin/test-window-requests"
"$w/bin/test-window-requests"
clang++ -std=c++20 -Wall -Wextra -Werror -fobjc-arc tests/login_item_test.mm -framework AppKit -framework CoreServices -o "$w/bin/test-login-item"
"$w/bin/test-login-item"
clang++ -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer -Iagent tests/signal_test.cpp -o "$w/bin/test-signal"
"$w/bin/test-signal"
clang++ -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer -I"$w/deps/prefix/include" tests/send_test.cpp "$w/deps/prefix/lib/libsodium.a" -o "$w/bin/test-send"
"$w/bin/test-send"
clang++ -std=c++20 -Wall -Wextra -Werror -fobjc-arc tests/offer_test.mm -framework Foundation -o "$w/bin/test-offer"
"$w/bin/test-offer"
for name in disk cpace control viewport input input_session input_probe exchange clipboard_bitmap file_route_fixture file_end batch turn_tls device_pages pulse ice_gather ice_restart continuity device_trust description_binding access video_profile video_budget view_budget file_limits transfer_progress file_history adaptive_video pattern display_geometry display_tracks display_session display_demand display_queue display_decode marker_readback decode_shared encoder_rate encoder_output codec_recovery inbox_policy account upgrade mobile_resume;do
  clang++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$w/deps/prefix/include" "tests/${name}_test.cpp" "$w/deps/prefix/lib/libsodium.a" -framework CoreFoundation -o "$w/bin/test-$name"
done
(cd "$w/tmp"; "$w/bin/test-disk")
(
  batch=$(mktemp -d "$w/tmp/batch-test-XXXXXXXX")
  trap 'rm -rf "$batch"' EXIT
  cd "$batch"; "$w/bin/test-batch"
)
(
  batch=$(mktemp -d "$w/tmp/batch-test-XXXXXXXX")
  trap 'rm -rf "$batch"' EXIT
  cd "$batch"; "$w/bin/test-mobile_resume"
)
"$w/bin/test-control"
"$w/bin/test-viewport"
"$w/bin/test-input"
"$w/bin/test-input_session"
(
  typing=$(mktemp -d "$w/tmp/typing-XXXXXXXX")
  trap 'rm -rf "$typing"' EXIT
  mkdir "$typing/profile";touch "$typing/profile/fixture-typing-commit"
  cd "$typing"; "$w/bin/test-input_probe"
)
"$w/bin/test-exchange"
"$w/bin/test-clipboard_bitmap"
"$w/bin/test-file_route_fixture"
"$w/bin/test-file_end"
"$w/bin/test-turn_tls"
"$w/bin/test-device_pages"
"$w/bin/test-pulse"
"$w/bin/test-ice_gather"
"$w/bin/test-ice_restart"
"$w/bin/test-continuity"
"$w/bin/test-device_trust"
"$w/bin/test-description_binding"
"$w/bin/test-access"
clang++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DAD_TEST_ORIGIN=1 \
  -I"$w/deps/prefix/include" tests/access_storage_test.cpp agent/identity.cpp \
  "$w/deps/prefix/lib/libsodium.a" -framework CoreFoundation -o "$w/bin/test-access-storage"
(
  profile=$(mktemp -d "$w/tmp/access-test-XXXXXXXX")
  trap 'rm -rf "$profile"' EXIT
  cd "$profile"; head -c 32 /dev/urandom | "$w/bin/test-access-storage"
)
"$w/bin/test-video_profile"
"$w/bin/test-video_budget"
"$w/bin/test-view_budget"
"$w/bin/test-file_limits"
"$w/bin/test-transfer_progress"
"$w/bin/test-file_history"
"$w/bin/test-adaptive_video"
"$w/bin/test-pattern"
"$w/bin/test-display_geometry"
"$w/bin/test-display_tracks"
"$w/bin/test-display_session"
"$w/bin/test-display_demand"
"$w/bin/test-display_queue"
"$w/bin/test-display_decode"
"$w/bin/test-marker_readback"
"$w/bin/test-decode_shared"
"$w/bin/test-encoder_rate"
"$w/bin/test-encoder_output"
"$w/bin/test-codec_recovery"
"$w/bin/test-inbox_policy"
"$w/bin/test-account"
"$w/bin/test-upgrade"
clang++ -std=c++20 -Wall -Wextra -Werror -fobjc-arc tests/platform_input_mac.mm -framework AppKit -framework CoreGraphics -o "$w/bin/test-platform-input"
mkdir -p "$w/build/ui/inputs"
HOME="$w/build/ui/inputs" "$w/bin/test-platform-input"
clang++ -std=c++20 -Wall -Wextra -Werror -fobjc-arc tests/viewport_mac.mm -framework AppKit -framework QuartzCore -o "$w/bin/test-appkit"
mkdir -p "$w/build/ui/inputs"
HOME="$w/build/ui/inputs" "$w/bin/test-appkit"
clang++ -std=c++20 -Wall -Wextra -Werror -fobjc-arc tests/trackpad_mac.mm -framework AppKit -framework QuartzCore -o "$w/bin/test-trackpad-mac"
HOME="$w/build/ui/inputs" "$w/bin/test-trackpad-mac"
clang++ -std=c++20 -Wall -Wextra -Werror -I"$w/deps/prefix/include" -fobjc-arc tests/clipboard_mac.mm "$w/deps/prefix/lib/libsodium.a" -framework AppKit -framework ImageIO -framework CoreGraphics -o "$w/bin/test-clipboard-mac"
HOME="$w/build/ui/inputs" "$w/bin/test-clipboard-mac"
"$w/bin/test-cpace" ../server/internal/cpace/testdata/x25519_sha512.json
(
 cd ../server
 mkdir -p bin
 dir=$(mktemp -d "$PWD/bin/native-cpace.XXXXXXXX")
 trap 'rm -f "$dir/peer.go";rmdir "$dir"' EXIT
 cp ../native/tests/cpace_cross.go "$dir/peer.go"
 GOPROXY="file://$HOME/go/pkg/mod/cache/download" go run -mod=readonly "$dir/peer.go" | "$w/bin/test-cpace" internal/cpace/testdata/x25519_sha512.json --cross
)
tests/quick_flow.sh
bash tests/account_ui.sh
python3 -Bu tests/settings_ui.py
python3 -Bu tests/device_ui.py
bench/build_backend.sh
python3 -B bench/lab.py
python3 -Bu bench/identity_check.py
python3 -Bu bench/renewal_storage.py
bash tests/keychain_flow.sh
python3 -Bu bench/interactive_check.py
python3 -Bu bench/agent_check.py --seconds 36 --warmup 5 --rounds 1 --faults
