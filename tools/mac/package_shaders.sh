#!/bin/bash
# DAO-NX (2026-12-29, gpu-occlusion): the shader files beside the NRO, from tools/mac/build_shaders.sh's GLSL, with the
# GLSL optimiser (tools/deko3d_glsl_opt.py) and the variants the game draws with compiled here, not on the console.
#
#   bash tools/mac/package_shaders.sh          (build_shaders.sh runs it as its last steps; alone: again over its GLSL)
#   RESUME=1 bash tools/mac/package_shaders.sh          (step 4 was stopped: go on with its variants, then step 5)
#
# Run 29 (2026-12-29): neither this port's shader build nor the ME2 package step it came from ran deko3d_glsl_opt.py:
# the console compiled SPIRV-Cross's GLSL as it is. Its passes rewrite forms uam compiles badly into ones with the same
# results (docs and each pass's notes in the tool). Left out: scale1 and fragscale (they make a package that draws at 1x
# only, and DAO draws its scene at 540p / 480p: deko3d::PackageScales would turn the scale off) and nullps (a
# diagnostic).
#
# Steps:
#   1. out/shaders/deko/glsl -> out/shaders/deko/glsl_opt (the passes)
#   2. each optimised shader's default variant compiled by uam (the PC build of the console's) -> glsl_opt_dksh/
#   3. the GLSL package (deko3d_glsl.bin) from glsl_opt (tools/renut_release_shaders.py)
#   4. deko3d_shaders.bin: the default variants, and the variants of every pipeline the game drew with in the pipeline
#      lists under out/shaders/pipeline_lists/ (the console's /switch/me2-nx/pipeline_list.bin, copied with the user's
#      OK), compiled by tools/deko3d_variant_cache.py as the renderer specialises them, so none is compiled during play
#   5. all of them in one compressed file (tools/deko3d_pack_cache.c), which the console reads into memory at the start
# Output (game data): app/out/renut_switch_release/deko3d_shaders_all.bin, what later builds add to, and in its sd/
# deko3d_glsl.bin and the compressed deko3d_shaders.bin.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
. "$ROOT/tools/mac/env.sh"
cd "$ROOT"
JOBS=${JOBS:-10}
W=out/shaders
REL=app/out/renut_switch_release
ALL=$REL/deko3d_shaders_all.bin
LOG=$W/package.log
LISTS=$W/pipeline_lists
[ -d "$W/deko/glsl" ] || { echo "no $W/deko/glsl: bash tools/mac/build_shaders.sh"; exit 1; }
[ -f app/out/renut_switch/shader_cache_switch.cpp ] || { echo "no shader table: bash tools/mac/build_shaders.sh"; exit 1; }
RESUME=${RESUME:-0}
[ "$RESUME" = 1 ] || : > "$LOG"
step() { echo "[$(date +%H:%M:%S)] package step $1 of 5: $2" | tee -a "$LOG"; }

if [ "$RESUME" != 1 ]; then
step 1 "the GLSL optimiser"
PASSES=$(python3 -c "import sys; sys.path.insert(0, 'tools'); import deko3d_glsl_opt as o; \
print(','.join(n for n, _ in o.PASSES if n not in ('scale1', 'fragscale', 'nullps')))")
rm -rf "$W/deko/glsl_opt" "$W/deko/glsl_opt_dksh"
python3 tools/deko3d_glsl_opt.py --in "$W/deko/glsl" --out "$W/deko/glsl_opt" --passes "$PASSES" --jobs "$JOBS" 2>&1 |
  sed -u 's/^/  /' | tee -a "$LOG"
n=$(ls "$W/deko/glsl" | grep -c '\.glsl$'); m=$(ls "$W/deko/glsl_opt" | grep -c '\.glsl$')
[ "$n" = "$m" ] || { echo "  $m optimised shaders for $n"; exit 1; }

step 2 "the default variants (uam)"
python3 - "$W/deko/glsl_opt" "$W/deko/glsl_opt_dksh" "$JOBS" <<'EOF' 2>&1 | sed -u 's/^/  /' | tee -a "$LOG"
import concurrent.futures, os, sys
from pathlib import Path
sys.path.insert(0, 'tools')
import deko3d_variant_cache as dvc
src, dst, jobs = Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3])
dst.mkdir(parents=True, exist_ok=True)
items = [(g.stem, 'vert' if g.name.startswith('vs_') else 'frag', g.read_bytes()) for g in sorted(src.glob('*.glsl'))]
failed = []
with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
    for stem, dksh, err in ex.map(dvc.compile_one, items):
        if dksh is None:
            failed.append(f'{stem}: {err}')
        else:
            (dst / (stem + '.dksh')).write_bytes(dksh)
print(f'{len(items)} shaders: {len(items) - len(failed)} compiled, {len(failed)} failed')
for f in failed[:20]:
    print('  FAILED', f)
sys.exit(1 if failed else 0)
EOF

step 3 "the GLSL package"
python3 tools/renut_release_shaders.py --glsl "$W/deko/glsl_opt" --cache app/out/renut_switch/shader_cache_switch.cpp \
  --out "$REL" 2>&1 | sed -u 's/^/  /' | tee -a "$LOG"
# That table is build_shaders.sh's: the shaders captured on the console since (add_shaders.sh) go back into it.
bash tools/mac/readd_captured_shaders.sh | sed -u 's/^/  /' | tee -a "$LOG"

step 4 "the DKSH cache: default variants and the pipeline lists' variants"
python3 - "$W/deko/glsl_opt" "$W/deko/glsl_opt_dksh" "$ALL" <<'EOF' | sed -u 's/^/  /' | tee -a "$LOG"
import struct, sys
from pathlib import Path
sys.path.insert(0, 'tools')
import deko3d_variant_cache
glsl_dir, dksh_dir, target = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
# The key is FNV-1a 64 of the GLSL text uam compiled: for a default variant, the shader's GLSL as it is in the package.
warm = {}
for glsl in sorted(glsl_dir.glob('*.glsl')):
    dksh = dksh_dir / (glsl.stem + '.dksh')
    if dksh.is_file():
        warm[deko3d_variant_cache.fnv1a64(glsl.read_bytes())] = dksh.read_bytes()
out = bytearray(b'BDKC' + struct.pack('<I', 1) + deko3d_variant_cache.TAG)
for key, d in sorted(warm.items()):
    out += struct.pack('<QI', key, len(d)) + d
target.parent.mkdir(parents=True, exist_ok=True)
target.write_bytes(out)
print(f'{target.name}: {len(warm)} default variants, {len(out) / 1048576:.1f} MB')
EOF
else
  [ -f "$ALL" ] || { echo "no $ALL to go on with: without RESUME=1"; exit 1; }
  step 4 "the DKSH cache, going on"
fi
list_args=()
for l in "$LISTS"/*.bin; do [ -f "$l" ] && list_args+=(--list "$l"); done
[ ${#list_args[@]} -gt 0 ] ||
  echo "  no pipeline list in $LISTS: only the usual variants; the others are built on the console" | tee -a "$LOG"
# ME1-NX (2026-12-30): --every-shader instead of DAO-NX's --all-pairs: 227 vertex shaders with 29,908 pixel shaders are
# 6.8 million pairs, and what one stage's code takes from the other is only which interpolators it uses
# (every_shader_pipelines in deko3d_variant_cache.py). --no-ab: without the variants of the settings that are only
# compared, each of which would double the file. ME2-NX (2026-12-31): --containers: a vertex shader only for the pixel
# shaders it can be drawn with. What is compiled is saved every 20,000 variants, for RESUME=1.
python3 tools/deko3d_variant_cache.py ${list_args[@]+"${list_args[@]}"} --every-shader --containers "$W/containers" --no-ab --glsl "$W/deko/glsl_opt" \
  --out "$ALL" --merge "$ALL" --jobs "$JOBS" > "$W/variants.log" 2>&1 ||
  { tail -20 "$W/variants.log"; exit 1; }
grep -v '^ *[0-9]*/[0-9]*$' "$W/variants.log" | sed -u 's/^/  /' | tee -a "$LOG"

step 5 "one compressed file"
bash tools/mac/pack_shaders.sh | sed -u 's/^/  /' | tee -a "$LOG"
ls -la "$REL"/sd/ | sed -u 's/^/  /' | tee -a "$LOG"
echo "[$(date +%H:%M:%S)] done: bash tools/mac/build_switch.sh build puts these beside the NRO" | tee -a "$LOG"
