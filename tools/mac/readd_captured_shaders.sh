#!/bin/bash
# ME1-NX (2026-12-30): the shaders captured on the console (converted by add_shaders.sh, one folder a time under
# out/shaders/add/) into the shader table again, after package_shaders.sh made it anew. Those already there are left alone.
set -euo pipefail
cd "$(dirname "$0")/../.."
for t in out/shaders/add/*/xenos/shader_cache.cpp; do
  [ -f "$t" ] || continue
  python3 tools/shader_table_add.py --into app/out/renut_switch_release/shader_cache_switch.cpp --new "$t"
done
