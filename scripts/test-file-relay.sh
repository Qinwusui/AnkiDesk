#!/usr/bin/env bash
# Runs two native desktop WebRTC peers against a short-lived, loopback-only TURN server.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
w=${ANKIDESK_WORK_DIR:?run through the external workspace}
export GOPROXY="file://$HOME/go/pkg/mod/cache/download"
[[ -x $w/bin/FileChannel && -x $w/bin/FileFixture ]] || { echo 'Build native/media/build-mac.sh file and native/transfer/build.sh mac first.' >&2; exit 2; }
export ANKIDESK_TEST_RELAY_DIR
ANKIDESK_TEST_RELAY_DIR=$(mktemp -d "${TMPDIR:-/tmp}/ankidesk-relay.XXXXXXXX")
cleanup() {
    touch "$ANKIDESK_TEST_RELAY_DIR/done"
    wait "$fixture" || true
    rm -rf -- "$ANKIDESK_TEST_RELAY_DIR"
}
(cd server && go test -timeout 180s -count=1 ./internal/turnsrv -run '^TestFileRelayFixture$') &
fixture=$!
trap cleanup EXIT
for i in {1..300}; do
    if [[ -f $ANKIDESK_TEST_RELAY_DIR/relay ]]; then break; fi
    kill -0 "$fixture" || exit 1
    sleep .1
done
[[ -f $ANKIDESK_TEST_RELAY_DIR/relay ]]
python3 -Bu native/bench/file_channel.py direct relay
touch "$ANKIDESK_TEST_RELAY_DIR/done"
wait "$fixture"
