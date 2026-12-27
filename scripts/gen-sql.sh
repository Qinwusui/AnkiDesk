#!/usr/bin/env bash
# Regenerates the type-safe query code in server/internal/store/db from the SQL migrations and queries.
# Needs only a Go toolchain: sqlc runs through "go run" at a pinned version.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT/server"
go run github.com/sqlc-dev/sqlc/cmd/sqlc@v1.31.1 generate
