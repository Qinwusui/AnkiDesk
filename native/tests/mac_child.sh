#!/bin/bash
# Both actions run on the same build host. The second binary deliberately
# takes the pre-26 action, not a simulated OS or a global change of directory.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
w=${ANKIDESK_WORK_DIR:?external workspace required}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]]
source ./macos-target.sh
runtime=$(mac_runtime)
fixture=$(mktemp -d "$w/tmp/ui-channel-XXXXXXXX")
trap 'rm -rf "$fixture"' EXIT
for mode in system pre26;do
  flags=()
  if [[ $mode == pre26 ]];then flags=(-DAD_TEST_ORIGIN=1 -DAD_TEST_PRE26_SPAWN=1);fi
  clang++ "${mac_flags[@]}" ${flags[@]+"${flags[@]}"} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
       -I"$runtime/include" tests/ui_channel_mac.cpp agent/child.cpp "$runtime/lib/libsodium.a" -o "$fixture/AnkiDeskQt"
  if [[ $mode == pre26 ]];then
    nm -m -u "$fixture/AnkiDeskQt" > "$fixture/imports"
    grep -q ' _posix_spawn_file_actions_addchdir_np ' "$fixture/imports"
    if grep -q ' _posix_spawn_file_actions_addchdir ' "$fixture/imports";then exit 1;fi
  fi
  printf '%s: ' "$mode"
  "$fixture/AnkiDeskQt" "$fixture"
done
