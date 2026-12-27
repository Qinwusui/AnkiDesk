#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../server"
w=${ANKIDESK_WORK_DIR:?run through external workspace}
mkdir -p "$w/bin"
export GOPROXY="file://$HOME/go/pkg/mod/cache/download"
for spec in 'ankideskd ./cmd/ankideskd' 'edge ./cmd/ankidesk-edge' 'ankidesk-turn ./cmd/ankidesk-turn' 'invites ../native/tests/invites.go';do
  read -r output target <<<"$spec"
  # A named source file outside this module cannot normally access internal/.
  # Build its temporary copy inside the ignored server/bin directory instead.
  if [[ $output = invites ]];then
    mkdir -p bin
    tmp=$(mktemp -d "$PWD/bin/native.XXXXXXXX")
    trap 'rm -f "$tmp/invites.go"; rmdir "$tmp"' EXIT
    cp "$target" "$tmp/invites.go"; target="$tmp/invites.go"
  fi
  go build -mod=readonly -buildvcs=false -trimpath -o "$w/bin/$output" "$target"
done
