#!/usr/bin/env python3
"""ME1-NX (2026-12-30): puts a small shader table's shaders into the big one, so that a few shaders captured on the console
do not mean converting all 30,000 again (tools/mac/add_shaders.sh).

    python3 tools/shader_table_add.py --into app/out/renut_switch_release/shader_cache_switch.cpp --new <shader_cache.cpp>

Both are XenosRecomp's shader_cache.cpp (the first as tools/renut_release_shaders.py leaves it: no SPIR-V). The entries
stay sorted by hash (the renderer searches them), the new ones' places in the vertex input and literal arrays move behind
the big table's. Hashes that are there already are left alone.
"""
import argparse
import os
import re
import sys


def array(text, name):
    """(start, end) of the lines between the braces of the array."""
    m = re.search(r'^[^\n]*\b' + name + r'\[\]\s*=\s*\{\n', text, re.M)
    if not m:
        sys.exit(f'shader_table_add: no {name}')
    return m.end(), text.index('\n};', m.end()) + 1


def rows(text, name):
    a, b = array(text, name)
    return [l for l in text[a:b].split('\n') if l.strip()]


ENTRY = re.compile(r'^\t\{ (0x[0-9A-Fa-f]+), (.*), (\d+), (\d+), (\d+), (\d+), (0x[0-9A-Fa-f]+) \},$')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--into', required=True)
    ap.add_argument('--new', required=True)
    a = ap.parse_args()
    big, new = open(a.into, encoding='utf-8').read(), open(a.new, encoding='utf-8').read()
    layout = [re.search(r'g_shaderCacheLayout = (\d+)', t) for t in (big, new)]
    if not all(layout) or layout[0].group(1) != layout[1].group(1):
        sys.exit('shader_table_add: the two tables have different layouts')
    entries = {}
    for line in rows(big, 'g_shaderCacheEntries'):
        m = ENTRY.match(line)
        if not m:
            sys.exit(f'shader_table_add: an entry in another form: {line[:120]}')
        entries[int(m.group(1), 16)] = line
    before = len(entries)
    inputs, literals = rows(big, 'g_shaderVertexInputs'), rows(big, 'g_shaderLiterals')
    base_inputs, base_literals = len(inputs), len(literals)
    added = 0
    for line in rows(new, 'g_shaderCacheEntries'):
        m = ENTRY.match(line)
        if not m:
            sys.exit(f'shader_table_add: a new entry in another form: {line[:120]}')
        h = int(m.group(1), 16)
        if h in entries:
            continue
        middle = m.group(2).split(', ')
        middle[0:4] = ['0', '0', '0', '0']  # no DXIL and no SPIR-V
        entries[h] = (f'\t{{ {m.group(1)}, {", ".join(middle)}, {int(m.group(3)) + base_inputs}, {m.group(4)}, '
                      f'{int(m.group(5)) + base_literals}, {m.group(6)}, {m.group(7)} }},')
        added += 1
    if added:
        inputs += rows(new, 'g_shaderVertexInputs')
        literals += rows(new, 'g_shaderLiterals')
    for name, lines in (('g_shaderLiterals', literals), ('g_shaderVertexInputs', inputs),
                        ('g_shaderCacheEntries', [entries[h] for h in sorted(entries)])):
        s, e = array(big, name)
        big = big[:s] + '\n'.join(lines) + '\n' + big[e:]
    big, n = re.subn(r'(g_shaderCacheEntryCount = )\d+', rf'\g<1>{len(entries)}', big)
    if n != 1:
        sys.exit('shader_table_add: no g_shaderCacheEntryCount')
    if added:
        open(a.into + '.tmp', 'w', encoding='utf-8', newline='\n').write(big)
        os.replace(a.into + '.tmp', a.into)
    print(f'shader_table_add: {added} shaders added to {before}')


if __name__ == '__main__':
    main()
