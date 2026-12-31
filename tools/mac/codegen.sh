#!/bin/bash
# Translates assets/game_root/default.xex to C++ in app/generated/.
# Takes ~7 minutes on an i7-9750H, then the flavour's post-codegen steps
# (tools/post_codegen.py, ~15 minutes): the optimised flavour of app/me2nx_codegen_flavor.toml.
# POST_CODEGEN=0 skips them (the generator's output as is).
#   bash tools/mac/codegen.sh
# Output: app/generated/ (never committed), out/default_image.bin (the patched image), out/codegen.log
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
REXGLUE="$ROOT/sdk/out/mac-amd64/Release/rexglue"
[ -x "$REXGLUE" ] || { echo "rexglue missing: bash tools/mac/build_rexglue.sh"; exit 1; }
[ -f "$ROOT/assets/game_root/default.xex" ] || { echo "assets/game_root/default.xex missing"; exit 1; }
mkdir -p "$ROOT/out"
cd "$ROOT/app"
export REX_MAX_JUMP_TABLE_ENTRIES=1024
export REXGLUE_DUMP_IMAGE="$ROOT/out/default_image.bin"
if ! "$REXGLUE" codegen me2nx_manifest.toml > "$ROOT/out/codegen.log" 2>&1; then
  tail -30 "$ROOT/out/codegen.log"
  echo "codegen failed, see out/codegen.log"
  exit 1
fi
tail -10 "$ROOT/out/codegen.log"
if [ "${POST_CODEGEN:-1}" = 1 ]; then
  cd "$ROOT"
  if ! REXSDK_DIR="$ROOT/sdk" python3 tools/post_codegen.py > "$ROOT/out/post_codegen.log" 2>&1; then
    tail -30 "$ROOT/out/post_codegen.log"
    echo "post_codegen failed, see out/post_codegen.log"
    exit 1
  fi
  tail -3 "$ROOT/out/post_codegen.log"
fi
