#!/bin/bash
# Configures the SDK for the macOS host and builds the rexglue code generator (sdk/out/mac-amd64/Release/rexglue).
#   bash tools/mac/build_rexglue.sh
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
LF="-fuse-ld=lld"
cd "$ROOT/sdk"
[ -f thirdparty/fmt/CMakeLists.txt ] || { echo "sdk/thirdparty incomplete: python3 tools/fetch_thirdparty.py"; exit 1; }
cmake --preset mac-amd64 \
  -DCMAKE_C_COMPILER="$ME2NX_LLVM/bin/clang" -DCMAKE_CXX_COMPILER="$ME2NX_LLVM/bin/clang++" \
  -DCMAKE_OSX_SYSROOT="$ME2NX_MACOS_SDK" \
  -DCMAKE_EXE_LINKER_FLAGS="$LF" -DCMAKE_SHARED_LINKER_FLAGS="$LF" -DCMAKE_MODULE_LINKER_FLAGS="$LF" \
  > "$ROOT/out/rexglue_configure.log" 2>&1 || { tail -30 "$ROOT/out/rexglue_configure.log"; exit 1; }
cmake --build out/build/mac-amd64 --config Release --target rexglue -j "${JOBS:-8}" \
  > "$ROOT/out/rexglue_build.log" 2>&1 || { grep -E "error" "$ROOT/out/rexglue_build.log" | head -30; exit 1; }
"$ROOT/sdk/out/mac-amd64/Release/rexglue" --version
