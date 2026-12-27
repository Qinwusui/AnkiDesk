#!/bin/bash
# Public archives consist solely of the three service executables. No environment files.
set -euo pipefail
cd "$(dirname "$0")/../../server"
out=${1:?absolute output directory required}
[[ $out = /* ]]
version=$(git rev-parse --verify HEAD)
mkdir -p "$out"
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
for arch in amd64 arm64; do
    CGO_ENABLED=0 GOOS=linux GOARCH=$arch go build -mod=readonly -trimpath -buildvcs=false \
        -ldflags="-s -w -X main.version=$version" -o "$stage/" ./cmd/ankideskd ./cmd/ankidesk-edge ./cmd/ankidesk-turn
    COPYFILE_DISABLE=1 tar -C "$stage" -czf "$out/ankidesk-server-linux-$arch.tar.gz" ankideskd ankidesk-edge ankidesk-turn
done
