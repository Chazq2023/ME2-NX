#!/bin/bash
# ME1-NX (2026-12-30): app/out/renut_switch_release/deko3d_shaders_all.bin (every compiled variant, as
# tools/deko3d_variant_cache.py writes them) -> sd/deko3d_shaders.bin, the compressed pack that goes beside the NRO
# (tools/deko3d_pack_cache.c, compiled here; needs Homebrew's zstd). About a minute.
#
#   bash tools/mac/pack_shaders.sh          (package_shaders.sh and add_shaders.sh run it as their last step)
set -euo pipefail
cd "$(dirname "$0")/../.."
REL=app/out/renut_switch_release
[ -f "$REL/deko3d_shaders_all.bin" ] || { echo "no $REL/deko3d_shaders_all.bin: bash tools/mac/package_shaders.sh"; exit 1; }
ZSTD=$(brew --prefix zstd 2> /dev/null || echo /usr/local)
mkdir -p out/tools
clang -O2 -Wall -Wextra -o out/tools/deko3d_pack_cache tools/deko3d_pack_cache.c -I"$ZSTD/include" -L"$ZSTD/lib" -lzstd
out/tools/deko3d_pack_cache "$REL/deko3d_shaders_all.bin" "$REL/sd/deko3d_shaders.bin.new" "${JOBS:-10}"
mv "$REL/sd/deko3d_shaders.bin.new" "$REL/sd/deko3d_shaders.bin"
