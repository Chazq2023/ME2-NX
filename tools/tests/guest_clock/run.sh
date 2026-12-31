#!/bin/bash
# The guest's clock on this computer, with stand-ins for the SDK's headers (stub/). About ten seconds.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
INC=(); if [ "$(uname)" = Darwin ]; then SDK="$(xcrun --show-sdk-path)"; INC=(-isysroot "$SDK" -isystem "$SDK/usr/include/c++/v1"); fi
c++ ${INC[@]+"${INC[@]}"} -std=c++20 -O2 -w -DREX_ARCH_AMD64=1 -I"$HERE/stub" -I"$ROOT/sdk/include" "$HERE/clock_test.cpp" "$ROOT/sdk/src/core/clock.cpp" -pthread -o "$T/clock_test"
"$T/clock_test"
