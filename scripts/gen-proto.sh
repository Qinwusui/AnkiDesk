#!/usr/bin/env bash
# Lints the Protobuf definitions and regenerates the Go code in server/internal/pb.
# Needs only a Go toolchain: buf and protoc-gen-go run through "go run" at pinned versions.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUF=(go run github.com/bufbuild/buf/cmd/buf@v1.75.0)

cd "$ROOT/proto"
"${BUF[@]}" lint
"${BUF[@]}" generate
