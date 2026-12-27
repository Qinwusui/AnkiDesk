#!/bin/bash
# Four non-installing NSIS controls. None contains product content or a registry write.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
w=${ANKIDESK_WORK_DIR:?run from the external worktree}
[[ $(stat -f '%d' "$w") == $(stat -f '%d' .) && $(stat -f '%d' "$w") != $(stat -f '%d' "$HOME") ]]
[[ $# == 0 ]] || exit 2
out=$(mktemp -d "$w/tmp/nsis-exit-controls-XXXXXXXX")
nsis="$w/deps/makensis/3.13"
export NSISDIR="$nsis/share/nsis"
for mode in plain prompt system prompt-system; do
    flags=()
    [[ $mode != *prompt* ]] || flags+=(-DSHOWCONFIRM)
    [[ $mode != *system* ]] || flags+=(-DSYSTEMCALL)
    "$nsis/bin/makensis" -NOCONFIG -V2 -WX ${flags[@]+"${flags[@]}"} "-DOUTPUT=$out/$mode.exe" nsis_exit_control.nsi
done
(cd "$out"; shasum -a 256 plain.exe prompt.exe system.exe prompt-system.exe > SHA256SUMS)
printf '%s\n' "$out"
