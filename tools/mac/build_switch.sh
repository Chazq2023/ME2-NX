#!/bin/bash
# DAO2-NX: builds the Switch NRO on macOS with devkitPro (devkitA64). The macOS counterpart of tools/nx/build_switch.sh,
# building in place (no copy to a Linux folder: that was for WSL's slow /mnt/c).
#
#   bash tools/mac/build_switch.sh [configure|build|all]...      (default: all = configure + build)
#
# Needs: app/generated (tools/mac/codegen.sh), sdk/thirdparty (python3 tools/fetch_thirdparty.py), devkitPro in
# /opt/devkitpro (dkp-pacman -S switch-dev switch-portlibs), cmake/ninja from tools/mac/env.sh.
#
# Variables:
#   DEV=1 (default)  no LTO: links in minutes. DEV=0: LTO, the release build (out/nx, much longer link).
#   JOBS (default 6) parallel compiles: each GCC job on the generated code takes 1-2 GB; this Mac has 16 GB.
#   LTO_JOBS (default 6) parallel LTO partitions (DEV=0 only). DAO's LTO link has 512 partitions of ~150 MB each:
#            the host's thread count (12 here) is the limit, not memory.
#   BUILD_DIR (default out/nx-dev, or out/nx with DEV=0) the build folder: a second build can compile beside one
#            that is still linking.
#   ME2NX_RENUT_GAME_HOOKS (default ON)  Renut's hooks on the game's own Direct3D; OFF: the renderer without them.
#   LOG=1 (default 0): a test build: it writes logs/ on the SD card and measures; without it nothing is written.
#   PGO=generate|use (default none), PGO_DIR (default out/pgo/profile): profile-guided builds, as Lazarus's docs/pgo.md.
#            generate: an instrumented NRO (out/nx-pgogen, no LTO) that writes pgo/sa2_pgo_<N>.stream next to itself
#            every 2 minutes and on HOME; bash tools/mac/pgo_merge.sh <folder with the streams> turns them into the
#            profile; use: the build reads it (with DEV=0, the PGO + LTO release). A profile fits only the code it was
#            recorded with: after a codegen change, record again.
#
# Output: out/sd/switch/me2-nx/me2.nro (copy the folder to the SD card's /switch/), and the unstripped ELF in
# out/deployments/<sha256 of the NRO>/me2.elf for reading crash stacks. Build log: <build dir>-build.log.
#
# The game's shaders: bash tools/mac/build_shaders.sh first (phase 6). It writes the shader table compiled into the NRO
# and the files that go beside it (deko3d_glsl.bin, deko3d_shaders.bin), which step build copies into
# out/sd/switch/me2-nx/. Without it the build still works, with an empty table: the renderer draws nothing.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
JOBS=${JOBS:-6}
LTO_JOBS=${LTO_JOBS:-6}
HOOKS=${ME2NX_RENUT_GAME_HOOKS:-ON}
if [ "${DEV:-1}" = 1 ]; then BUILD="$ROOT/out/nx-dev"; LTO=OFF; else BUILD="$ROOT/out/nx"; LTO=ON; fi
PGO=${PGO:-}
PGO_DIR=${PGO_DIR:-$ROOT/out/pgo/profile}
case "$PGO" in
  "") ;;
  generate) BUILD="$ROOT/out/nx-pgogen"; LTO=OFF ;;
  use) [ -d "$PGO_DIR" ] && ls "$PGO_DIR"/*.gcda > /dev/null 2>&1 ||
         { echo "PGO=use: no profile in $PGO_DIR (bash tools/mac/pgo_merge.sh <streams>)"; exit 1; } ;;
  *) echo "PGO must be empty, generate or use (got $PGO)"; exit 1 ;;
esac
BUILD=${BUILD_DIR:-$BUILD}
OUT_SD="$ROOT/out/sd/switch/me2-nx"

check_inputs() {
  [ -f "$ROOT/app/generated/rexglue.cmake" ] || { echo "app/generated missing: bash tools/mac/codegen.sh"; exit 1; }
  [ -f "$ROOT/sdk/thirdparty/fmt/CMakeLists.txt" ] || { echo "sdk/thirdparty incomplete: python3 tools/fetch_thirdparty.py"; exit 1; }
  [ -f "$DEVKITPRO/libnx/switch.specs" ] || { echo "devkitPro missing in $DEVKITPRO: README, \"Building\", step 0"; exit 1; }
  [ -x "$ROOT/out/deko3d_tools/uam-build/uam" ] || { echo "host shader tools missing: bash tools/mac/build_deko_tools.sh"; exit 1; }
  # FFmpeg's config.h for Horizon (upstream's says "no config" there); tools/nx/build_switch.sh copied it at sync.
  cmp -s "$ROOT/tools/nx/ffmpeg_config.h" "$ROOT/sdk/thirdparty/FFmpeg/config.h" ||
    cp -p "$ROOT/tools/nx/ffmpeg_config.h" "$ROOT/sdk/thirdparty/FFmpeg/config.h"
  # Renut's table of the game's shaders: tools/mac/build_shaders.sh writes the real one. Without it, an empty table in
  # the renderer's layout (kShaderCacheLayout, gpu/shaders/shader_cache.h): every lookup finds nothing.
  # Rewritten (only when it changes) while it is this script's own placeholder; a real table is never touched.
  local cache="$ROOT/app/out/renut_switch_release/shader_cache_switch.cpp"
  local marker="// Written by tools/mac/build_switch.sh: an EMPTY shader table"
  if [ ! -f "$cache" ] || head -1 "$cache" | grep -qF "$marker"; then
    mkdir -p "$(dirname "$cache")"
    local layout
    layout=$(sed -nE 's/^constexpr uint32_t kShaderCacheLayout = ([0-9]+);/\1/p' \
      "$ROOT/app/src/renut_engine/gpu/shaders/shader_cache.h")
    cat > "$cache.new" <<EOF
$marker (no game shaders converted yet).
#include "shader_cache.h"
ShaderCacheEntry g_shaderCacheEntries[1] = {};
const size_t g_shaderCacheEntryCount = 0;
ShaderLiteral g_shaderLiterals[1] = {};
ShaderVertexInput g_shaderVertexInputs[1] = {};
const uint32_t g_shaderCacheLayout = $layout;
extern "C" const uint8_t g_compressedSpirvCache[1] = {0};
const size_t g_spirvCacheCompressedSize = 0;
const size_t g_spirvCacheDecompressedSize = 0;
const uint8_t g_compressedDxilCache[1] = {0};
const size_t g_dxilCacheCompressedSize = 0;
const size_t g_dxilCacheDecompressedSize = 0;
EOF
    if cmp -s "$cache.new" "$cache"; then rm -f "$cache.new"; else
      mv "$cache.new" "$cache"
      echo "build_switch: no game shader table yet: wrote an empty one (layout $layout)"
    fi
  fi
}

step_configure() {
  check_inputs
  mkdir -p "$ROOT/out"
  cmake -S "$ROOT/app" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DMGR_SWITCH_LTO=$LTO \
    -DMGR_SWITCH_LTO_JOBS=$LTO_JOBS \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/switch/cmake/switch-devkitA64.cmake" -DDEVKITPRO="$DEVKITPRO" \
    -DREXGLUE_SWITCH_NO_NVK=ON \
    -DMGR_RENUT_RENDERER=ON -DMGR_NATIVE_RENDERER=OFF -DMGR_RENUT_RELEASE_SHADERS=ON \
    -DREXGLUE_RECOMP_DEBUG_INFO=none -DREXGLUE_BUILD_HOST_TOOLS=OFF \
    -DPython3_EXECUTABLE="$(command -v python3)" -DPYTHON_EXECUTABLE="$(command -v python3)" \
    -DBANJO_DEKO3D_SPIRV_CROSS="$ROOT/out/deko3d_tools/spirv-cross-build/spirv-cross" \
    -DBANJO_DEKO3D_UAM="$ROOT/out/deko3d_tools/uam-build/uam" \
    -DME2NX_RENUT_GAME_HOOKS=$HOOKS -DME2_PGO="$PGO" -DME2_PGO_DIR="$PGO_DIR" \
    > "$BUILD-configure.log" 2>&1 || { tail -40 "$BUILD-configure.log"; exit 1; }
  tail -3 "$BUILD-configure.log"
}

step_build() {
  check_inputs
  # The shader table compiled in and the GLSL package beside the NRO name the same shaders (not the empty table).
  head -1 "$ROOT/app/out/renut_switch_release/shader_cache_switch.cpp" | grep -qF "an EMPTY shader table" ||
    python3 "$ROOT/tools/check_shader_table.py" "$ROOT/app/out/renut_switch_release" || exit 1
  [ -f "$BUILD/CMakeCache.txt" ] || step_configure
  # The PGO mode is kept in the build folder: set it again when it changed (a folder configured before PGO existed
  # here has no entry, which is the same as none).
  if ! grep -q "^ME2_PGO:STRING=$PGO\$" "$BUILD/CMakeCache.txt" ||
     ! grep -q "^ME2_PGO_DIR:PATH=$PGO_DIR\$" "$BUILD/CMakeCache.txt"; then
    if [ -n "$PGO" ] || grep -q "^ME2_PGO:STRING=." "$BUILD/CMakeCache.txt"; then
      cmake "$BUILD" -DME2_PGO="$PGO" -DME2_PGO_DIR="$PGO_DIR" > /dev/null
      echo "build_switch: PGO mode now '${PGO:-none}' in $BUILD"
    fi
  fi
  # PGO=use: GCC reads the profile when it compiles, and ninja does not know the .gcda files are inputs, so a new
  # profile (another session merged) would only relink the old objects. When the profile differs from the one this
  # folder was compiled with, the objects of the targets CMakeLists.txt gives -fprofile-use are deleted.
  if [ "$PGO" = use ]; then
    local fp stamp="$BUILD/pgo-profile.sha256"
    fp=$(cat "$PGO_DIR"/*.gcda | shasum -a 256 | cut -c1-64)
    if [ "$(cat "$stamp" 2>/dev/null)" != "$fp" ]; then
      local t
      for t in sa2_recomp sa2 mgr_renut_gpu; do
        [ -d "$BUILD/CMakeFiles/$t.dir" ] && find "$BUILD/CMakeFiles/$t.dir" -name '*.obj' -delete
      done
      echo "build_switch: new PGO profile: the profiled targets' objects are recompiled"
    fi
  fi
  # The build's identity in the log's first lines (me2nx_main.cpp reads it when present; not committed).
  printf '#define ME2NX_BUILD_STAMP "%s %s%s"\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
    "$(git -C "$ROOT" rev-parse --short HEAD)" "$(git -C "$ROOT" diff --quiet || echo '+dirty')" \
    > "$ROOT/app/me2nx_src/me2nx_build_stamp.h"
  # LOG=1: a test build, which writes its log and what each frame of the game's thread was spent on (me2nx_main.cpp).
  [ "${LOG:-0}" = 1 ] && echo '#define ME2NX_TEST_LOG 1' >> "$ROOT/app/me2nx_src/me2nx_build_stamp.h"
  local t0=$(date +%s)
  cmake --build "$BUILD" --target sa2 -j "$JOBS" > "$BUILD-build.log" 2>&1 ||
    { grep -n -m 30 -E "error|undefined reference" "$BUILD-build.log"; tail -20 "$BUILD-build.log"; exit 1; }
  echo "build took $(( $(date +%s) - t0 )) s (JOBS=$JOBS, LTO=$LTO, PGO=${PGO:-none})"
  [ "$PGO" = use ] && cat "$PGO_DIR"/*.gcda | shasum -a 256 | cut -c1-64 > "$BUILD/pgo-profile.sha256"
  # The console's C library has no thread detach: std::thread::detach() throws there and the game ends (run 13), though it
  # works on a computer. StartLongLivedThread (banjo_renut_tuning.h) is the way.
  if /opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm "$BUILD/sa2" | grep -q "_ZNSt6thread6detachEv"; then
    echo "build_switch: error: something calls std::thread::detach(), which ends the game on the console"; exit 1
  fi
  # Deploy: the NRO for the SD card, and its unstripped ELF kept by the NRO's hash for crash stacks.
  local sha
  sha=$(shasum -a 256 "$BUILD/sa2.nro" | cut -c1-16)
  mkdir -p "$OUT_SD" "$ROOT/out/deployments/$sha"
  cp -p "$BUILD/sa2.nro" "$OUT_SD/me2.nro"
  cp -p "$BUILD/sa2" "$ROOT/out/deployments/$sha/me2.elf"
  echo "NRO: $OUT_SD/me2.nro ($(du -h "$OUT_SD/me2.nro" | cut -f1)); ELF kept as out/deployments/$sha/me2.elf"
  # The game's shaders beside the NRO (tools/mac/build_shaders.sh), when the table compiled in is the real one.
  local cache="$ROOT/app/out/renut_switch_release/shader_cache_switch.cpp" f
  if head -1 "$cache" | grep -qF "an EMPTY shader table"; then
    echo "no game shaders (bash tools/mac/build_shaders.sh): the renderer draws nothing"
  else
    for f in deko3d_glsl.bin deko3d_shaders.bin; do
      cp -p "$ROOT/app/out/renut_switch_release/sd/$f" "$OUT_SD/$f"
      echo "beside the NRO: $f ($(du -h "$OUT_SD/$f" | cut -f1))"
    done
  fi
}

steps=("$@"); [ ${#steps[@]} -eq 0 ] && steps=(all)
for s in "${steps[@]}"; do
  if [ "$s" = all ]; then step_configure; step_build
  else "step_$s"; fi
done
