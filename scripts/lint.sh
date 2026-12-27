#!/usr/bin/env bash
# Runs every linter: ktlint and detekt on the Kotlin sources, golangci-lint on the Go server.
#   scripts/lint.sh            check only
#   scripts/lint.sh --format   let ktlint fix what it can, then check
# The Kotlin tools are downloaded once from Maven Central into ~/.cache/ankidesk/lint and
# checked against the published SHA-1. Needs a JDK and a Go toolchain.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CACHE=${ANKIDESK_LINT_CACHE:-$HOME/.cache/ankidesk/lint}
CENTRAL=https://repo1.maven.org/maven2
KTLINT_VERSION=1.8.0
DETEKT_VERSION=2.0.0-alpha.6
GOLANGCI_VERSION=v2.15.0

# Prints the path of the tool's jar, downloading and verifying it first if needed.
fetch() {
  local name=$1 version=$2 url=$3
  local jar="$CACHE/$name-$version/$name.jar" want got
  if [ ! -s "$jar" ]; then
    mkdir -p "$(dirname "$jar")"
    curl -fsSL --connect-timeout 20 --max-time 600 -o "$jar.part" "$url"
    want=$(curl -fsSL -m 30 "$url.sha1" | awk '{print $1}')
    got=$(shasum -a 1 "$jar.part" | awk '{print $1}')
    if [ -z "$want" ] || [ "$want" != "$got" ]; then
      rm -f "$jar.part"
      echo "checksum mismatch for $name $version" >&2
      exit 1
    fi
    mv "$jar.part" "$jar"
  fi
  echo "$jar"
}

# Runs a jar and drops the JVM's own deprecation warnings about the tool's internals.
run_jar() {
  java -jar "$@" 2> >(grep -v '^WARNING: ' >&2)
}

ktlint=$(fetch ktlint "$KTLINT_VERSION" "$CENTRAL/com/pinterest/ktlint/ktlint-cli/$KTLINT_VERSION/ktlint-cli-$KTLINT_VERSION-all.jar")
detekt=$(fetch detekt "$DETEKT_VERSION" "$CENTRAL/dev/detekt/detekt-cli/$DETEKT_VERSION/detekt-cli-$DETEKT_VERSION-all.jar")
failed=0

cd "$ROOT/clients"
sources=('**/*.kt' '**/*.kts' '!**/build/**')
if [ "${1:-}" = "--format" ]; then
  run_jar "$ktlint" --format "${sources[@]}" >/dev/null || true
fi
echo "== ktlint"
run_jar "$ktlint" "${sources[@]}" || failed=1

echo "== detekt"
run_jar "$detekt" --input "$ROOT/clients" --excludes '**/build/**' \
  --config "$ROOT/clients/config/detekt.yml" --build-upon-default-config || failed=1

echo "== golangci-lint"
go -C "$ROOT/server" run "github.com/golangci/golangci-lint/v2/cmd/golangci-lint@$GOLANGCI_VERSION" run ./... || failed=1

exit "$failed"
