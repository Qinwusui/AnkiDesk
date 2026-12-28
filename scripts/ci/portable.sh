#!/bin/bash
# Pure C++ tests for macOS and Linux. The Windows job uses MSVC.
set -euo pipefail
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
for suite in signal window_requests viewport display_geometry file_route_fixture input_session; do
    "${CXX:-c++}" -std=c++20 -Wall -Wextra -pthread -Inative/agent "native/tests/${suite}_test.cpp" -o "$build/$suite"
    "$build/$suite"
done
