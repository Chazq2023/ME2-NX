#!/bin/bash
# DAO-NX (phase 6): the game's shaders for the Switch, converted on this computer from YOUR game, before it runs.
#
#   bash tools/mac/build_shaders.sh            (HLSL=1: also XenosRecomp's HLSL, for reading; 2 GB)
#
# Input (never committed, game data):
#   out/shaders/dump/      every shader container of the game's packages (python3 tools/me2nx_extract_shaders.py,
#                          with --dlc <the unpacked DLC> theirs too): 30,830
#   out/shaders/capture/   shaders the game makes while it runs and the packages do not have, copied from the console's
#                          /switch/me2-nx/shader_capture/ (the renderer writes there every shader missing from its table)
# Needs: bash tools/mac/build_deko_tools.sh (XenosRecomp, SPIRV-Cross, uam), zstd on PATH; 5 GB free for the work files.
#
# ME1-NX (2026-12-30): Mass Effect has 30,000 shaders where Dragon Age II had 739 (Unreal Engine 3 compiles one for every
# material with every kind of light and mesh), so: no file lists on command lines, no SPIR-V for Vulkan (deko3d never
# reads it), uam only once a shader has its final text (package_shaders.sh).
#
# Steps:
#   1. XenosRecomp (Renut's): containers -> HLSL -> SPIR-V, and the renderer's shader table (shader_cache.cpp)
#   2. tools/deko3d_shaders.py: SPIR-V -> GLSL (SPIRV-Cross + tools/deko3d_glsl.py)
#   3. tools/me2_scale34_patch.py: render-scale code 4 = 3/4 (540p) in the shaders that read it (render_scale.h)
#   4. the Switch's shader table without SPIR-V
#   5. tools/mac/package_shaders.sh: the GLSL optimiser (tools/deko3d_glsl_opt.py), the GLSL package, and the DKSH cache
#      of the usual variants and of the pipeline lists' variants, with its index
#
# Output: app/out/renut_switch_release/shader_cache_switch.cpp (compiled into the NRO by tools/mac/build_switch.sh,
# which replaces its empty placeholder table), and in app/out/renut_switch_release/sd/ the files that go beside the
# NRO: deko3d_glsl.bin, deko3d_shaders.bin. Work folders under out/shaders/. Log: out/shaders/build.log.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
cd "$ROOT"
JOBS=${JOBS:-10}
TOOLS=out/deko3d_tools
XENOS=$TOOLS/xenos-build/XenosRecomp/XenosRecomp
W=out/shaders
REL=app/out/renut_switch_release
LOG=$W/build.log

for t in "$XENOS" "$TOOLS/spirv-cross-build/spirv-cross" "$TOOLS/uam-build/uam"; do
  [ -x "$t" ] || { echo "missing $t: bash tools/mac/build_deko_tools.sh"; exit 1; }
done
command -v zstd > /dev/null || { echo "zstd missing on PATH"; exit 1; }
[ -n "$(find "$W/dump" -name '*.bin' -print -quit 2>/dev/null)" ] || { echo "no $W/dump/*.bin: python3 tools/me2nx_extract_shaders.py"; exit 1; }
: > "$LOG"
step() { echo "[$(date +%H:%M:%S)] step $1 of 5: $2" | tee -a "$LOG"; }

step 1 "XenosRecomp: containers -> SPIR-V and the shader table"
rm -rf "$W/containers" "$W/xenos" "$W/deko" "$W/pcsc" "$W/scale34_backup"
mkdir -p "$W/containers" "$W/xenos" "$W/pcsc/renut_gpu"
python3 - "$W/containers" "$W/dump" "$W/capture" <<'EOF' | sed -u 's/^/  /' | tee -a "$LOG"
import os, sys
target, counts = sys.argv[1], []
for folder in sys.argv[2:]:
    names = [n for n in os.listdir(folder) if n.endswith('.bin') and n[0] != '.'] if os.path.isdir(folder) else []
    new = [n for n in names if not os.path.exists(os.path.join(target, n))]
    for n in new:
        os.link(os.path.join(folder, n), os.path.join(target, n))
    counts.append(len(new))
print(f'{sum(counts)} containers ({counts[1]} captured on the console and not in the packages)')
EOF
n=$(ls "$W/containers" | wc -l | tr -d ' ')
hlsl=()
if [ "${HLSL:-0}" = 1 ]; then hlsl=("$W/xenos/hlsl"); fi
XENOS_RECOMP_DEKO_ONLY=1 XENOS_RECOMP_JOBS="$JOBS" BANJO_DEKO3D_SPIRV_DIR="$ROOT/$W/xenos/spirv" \
  "$XENOS" "$W/containers" "$W/xenos/shader_cache.cpp" \
  app/thirdparty/reblue-XenosRecomp/XenosRecomp/shader_common.h ${hlsl[@]+"${hlsl[@]}"} > "$W/xenos/xenos.log" 2>&1 ||
  { grep -v '^Recompiling' "$W/xenos/xenos.log" | tail -30; exit 1; }
grep -v '^Recompiling' "$W/xenos/xenos.log" | sed -u 's/^/  /' | tee -a "$LOG"
spv=$(ls "$W/xenos/spirv" | grep -c '\.spv$' || true)
[ "$spv" = "$n" ] || { echo "  $spv SPIR-V for $n containers"; exit 1; }

step 2 "SPIR-V -> GLSL"
python3 tools/deko3d_shaders.py --spirv "$W/xenos/spirv" --out "$W/deko" --jobs "$JOBS" --no-uam > "$W/deko.log" 2>&1 ||
  { tail -30 "$W/deko.log"; exit 1; }
grep -v '^[0-9]*/[0-9]*$' "$W/deko.log" | sed -u 's/^/  /' | tee -a "$LOG"
grep -q "^$n shaders: $n compiled, 0 failed" "$W/deko.log" || { echo "  not every shader converted: $W/deko/report.txt"; exit 1; }

step 3 "540p: the shaders that read the render-scale code"
grep -rlF '>> 26u) & 7u' "$W/deko/glsl" > "$W/scale34_list.txt" || true
if [ -s "$W/scale34_list.txt" ]; then
  python3 tools/me2_scale34_patch.py "$W/scale34_list.txt" "$W/deko" --no-uam | sed -u 's/^/  /' | tee -a "$LOG"
fi
if grep -rl '== 4u) ? 3\.0 :' "$W/deko/glsl" 2>/dev/null | grep -q .; then
  echo "  GLSL still has the scale code 4 = 3.0"; exit 1
fi

step 4 "the Switch's shader table"
cp "$W/xenos/shader_cache.cpp" "$W/pcsc/renut_gpu/shader_cache.cpp"
python3 tools/renut_switch_shader_cache.py --pc "$W/pcsc" | sed -u 's/^/  /' | tee -a "$LOG"

# DAO-NX (2026-12-29): the GLSL optimiser, the package and the DKSH cache with the pipeline lists' variants.
step 5 "the files beside the NRO (tools/mac/package_shaders.sh)"
bash tools/mac/package_shaders.sh
