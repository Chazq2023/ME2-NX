#!/usr/bin/env python3
"""ME1-NX (2026-12-30): the shader table compiled into the NRO must name every shader of the GLSL package beside it.

    python3 tools/check_shader_table.py [app/out/renut_switch_release]

Run 9 went out with a table made anew from the packages' shaders, without the 24 that the console had captured (Unreal's
own and the menus'): no menus, text or movies, although the files beside the NRO had all of them. build_switch.sh runs this
before it compiles.
"""
import re
import struct
import sys

folder = sys.argv[1] if len(sys.argv) > 1 else 'app/out/renut_switch_release'
with open(f'{folder}/shader_cache_switch.cpp', encoding='utf-8') as f:
    table = {int(h, 16) for h in re.findall(r'^\t\{ (0x[0-9A-Fa-f]+), 0, 0, 0, 0,', f.read(), re.M)}
with open(f'{folder}/sd/deko3d_glsl.bin', 'rb') as f:
    pack = f.read()
magic, version, count, _, table_at, _ = struct.unpack_from('<4s5I', pack)
if magic != b'BDKG' or version != 1:
    sys.exit('check_shader_table: not a GLSL package')
glsl = {struct.unpack_from('<Q', pack, table_at + 56 * i)[0] for i in range(count)}
if table != glsl:
    lacks, extra = sorted(glsl - table), sorted(table - glsl)
    sys.exit(f'check_shader_table: the table and the GLSL package differ: the table lacks {len(lacks)} '
             f'{[f"{h:016X}" for h in lacks[:4]]}, the package lacks {len(extra)} {[f"{h:016X}" for h in extra[:4]]}. '
             'Captured shaders are put back by: bash tools/mac/readd_captured_shaders.sh')
print(f'shader table: {len(table)} shaders, the same as in the GLSL package')
