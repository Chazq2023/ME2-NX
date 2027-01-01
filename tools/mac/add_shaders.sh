#!/bin/bash
# ME1-NX (2026-12-30): adds the shaders the console captured to the ones already converted, in minutes: build_shaders.sh
# takes an hour and a half for all 30,830.
#
#   bash tools/mac/add_shaders.sh        then: bash tools/mac/build_switch.sh build
#
# Mass Effect compiles some of its shaders itself while it runs (Unreal's and the menus' own ones), so no package has them.
# The renderer saves each one it does not know on the SD card in /switch/me2-nx/shader_capture/; copy those to
# out/shaders/capture/ (and /switch/me2-nx/pipeline_list.bin to out/shaders/pipeline_lists/<any name>.bin: the pipelines
# the run used, whose variants are made too).
#
# Needs a finished build_shaders.sh. Changes what that made: out/shaders/deko/, and in app/out/renut_switch_release/ the
# shader table (compiled into the NRO) and sd/ (the three files beside it). Its own work files stay in out/shaders/add/.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
cd "$ROOT"
JOBS=${JOBS:-10}
W=out/shaders
REL=app/out/renut_switch_release
A=$W/add/$(date +%Y%m%d-%H%M%S)
LOG=$W/add.log
TOOLS=out/deko3d_tools
[ -f "$REL/shader_cache_switch.cpp" ] && [ -f "$REL/deko3d_shaders_all.bin" ] && [ -d "$W/deko/glsl_opt" ] ||
  { echo "first: bash tools/mac/build_shaders.sh"; exit 1; }
: > "$LOG"
say() { echo "[$(date +%H:%M:%S)] $*" | tee -a "$LOG"; }

mkdir -p "$A/containers" "$A/xenos"
python3 - "$W/capture" "$A/containers" "$REL/shader_cache_switch.cpp" <<'EOP' | tee -a "$LOG"
import os, re, shutil, sys
have = {int(h, 16) for h in re.findall(r'^\t\{ (0x[0-9A-Fa-f]+), 0, 0, 0, 0,', open(sys.argv[3]).read(), re.M)}
names = sorted(n for n in os.listdir(sys.argv[1]) if re.fullmatch(r'[vp]s_[0-9a-f]{16}\.bin', n)) if os.path.isdir(sys.argv[1]) else []
new = [n for n in names if int(n[3:19], 16) not in have]
for n in new:
    shutil.copyfile(os.path.join(sys.argv[1], n), os.path.join(sys.argv[2], n))
print(f'  {len(names)} captured shaders, {len(new)} of them new; {len(have)} in the table')
EOP
n=$(ls "$A/containers" | wc -l | tr -d ' ')
if [ "$n" -gt 0 ]; then
  say "1 of 3: converting $n shaders"
  XENOS_RECOMP_DEKO_ONLY=1 XENOS_RECOMP_JOBS="$JOBS" BANJO_DEKO3D_SPIRV_DIR="$ROOT/$A/xenos/spirv" \
    "$TOOLS/xenos-build/XenosRecomp/XenosRecomp" "$A/containers" "$A/xenos/shader_cache.cpp" \
    app/thirdparty/reblue-XenosRecomp/XenosRecomp/shader_common.h > "$A/xenos.log" 2>&1 || { tail -20 "$A/xenos.log"; exit 1; }
  python3 tools/deko3d_shaders.py --spirv "$A/xenos/spirv" --out "$A/deko" --jobs "$JOBS" --no-uam > "$A/deko.log" 2>&1 ||
    { tail -20 "$A/deko.log"; exit 1; }
  grep -q "^$n shaders: $n compiled, 0 failed" "$A/deko.log" || { echo "  not every shader converted: $A/deko/report.txt"; exit 1; }
  grep -rlF '>> 26u) & 7u' "$A/deko/glsl" > "$A/scale34_list.txt" || true
  if [ -s "$A/scale34_list.txt" ]; then
    python3 tools/me2_scale34_patch.py "$A/scale34_list.txt" "$A/deko" --no-uam | tee -a "$LOG"
  fi
  PASSES=$(python3 -c "import sys; sys.path.insert(0, 'tools'); import deko3d_glsl_opt as o; \
print(','.join(n for n, _ in o.PASSES if n not in ('scale1', 'fragscale', 'nullps')))")
  python3 tools/deko3d_glsl_opt.py --in "$A/deko/glsl" --out "$A/deko/glsl_opt" --passes "$PASSES" --jobs "$JOBS" | tail -1 | tee -a "$LOG"
  cp "$A"/containers/*.bin "$W/containers/"
  cp "$A"/deko/glsl/*.glsl "$W/deko/glsl/"
  cp "$A"/deko/glsl_opt/*.glsl "$W/deko/glsl_opt/"
  python3 tools/shader_table_add.py --into "$REL/shader_cache_switch.cpp" --new "$A/xenos/shader_cache.cpp" | tee -a "$LOG"
  say "2 of 3: the GLSL package"
  mkdir -p "$A/pkg"
  python3 tools/deko3d_shader_package.py --glsl "$W/deko/glsl_opt" --out "$A/pkg" --any-scale --jobs "$JOBS" | tail -1 | tee -a "$LOG"
  cp "$A/pkg/deko3d_glsl.bin" "$REL/sd/deko3d_glsl.bin"
fi
say "3 of 3: the variants that are missing"
lists=()
for l in "$W"/pipeline_lists/*.bin; do [ -f "$l" ] && lists+=(--list "$l"); done
python3 tools/deko3d_variant_cache.py ${lists[@]+"${lists[@]}"} --every-shader --containers "$W/containers" --no-ab --glsl "$W/deko/glsl_opt" \
  --out "$REL/deko3d_shaders_all.bin" --merge "$REL/deko3d_shaders_all.bin" --jobs "$JOBS" > "$A/variants.log" 2>&1 ||
  { tail -20 "$A/variants.log"; exit 1; }
grep -v '^ *[0-9]*/[0-9]*$' "$A/variants.log" | tee -a "$LOG"
bash tools/mac/pack_shaders.sh | tee -a "$LOG"
say "done: bash tools/mac/build_switch.sh build"
