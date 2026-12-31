#!/bin/bash
# The switchable log on this computer, with ThreadSanitizer. About a minute (compiling the SDK's logging).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../../.." && pwd)"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
INC=(); if [ "$(uname)" = Darwin ]; then SDK="$(xcrun --show-sdk-path)"; INC=(-isysroot "$SDK" -isystem "$SDK/usr/include/c++/v1"); fi
P="$ROOT/sdk/thirdparty"
FLAGS=(${INC[@]+"${INC[@]}"} -std=c++20 -O1 -g -w -fsanitize=thread -DSPDLOG_FMT_EXTERNAL -DFMT_HEADER_ONLY -DREX_PLATFORM_MAC=1
  -I"$HERE/stub" -I"$ROOT/sdk/include" -I"$ROOT/sdk/src/core" -I"$P/spdlog/include" -I"$P/fmt/include" -I"$P/tomlplusplus/include" -I"$P/cli11/include")
pids=()
for f in "$ROOT/sdk/src/core/logging.cpp" "$ROOT/sdk/src/core/cvar.cpp" "$HERE/test.cpp" "$HERE/stub/stub.cpp"; do
  c++ "${FLAGS[@]}" -c "$f" -o "$T/$(basename "$f").o" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
c++ "${FLAGS[@]}" "$T"/*.o -pthread -o "$T/test"
"$T/test" "$T"
