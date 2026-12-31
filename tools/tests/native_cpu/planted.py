#!/usr/bin/env python3
"""Does native_test.py notice a mistake? Plants one at a time in a copy of the native code; each must be reported.

  python3 tools/tests/native_cpu/planted.py [--image out/default_image.bin] [--seconds 25]
"""
import argparse, os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../..'))
ap = argparse.ArgumentParser()
ap.add_argument('--image', default=os.path.join(ROOT, 'out/default_image.bin'))
ap.add_argument('--seconds', type=float, default=25)
ap.add_argument('--only', default='', help='one part: purge, objects, names, copies, bones')
A = ap.parse_args()
NAMES, HOOKS, BONES, BONE_HOOKS = 'me2nx_object_names.h', 'me2nx_native_cpu.cpp', 'me2nx_bones.h', 'me2nx_native_bones.cpp'
MISTAKES = (   # part, file, what is there, what is put in its place
    ('purge', HOOKS, 'Store(base, kWaitingCount, Load(base, kWaitingCount) + 1);', ''),
    ('purge', HOOKS, 'Store(base, list + uint32_t(place) * 4, Load(base, list + last * 4));', ''),
    ('purge', HOOKS, 'Store(base, kFreeingFlagged, before);', ''),
    ('purge', HOOKS, '& 0x200) != 0', '& 0x400) != 0'),
    ('purge', HOOKS, 'if (Load(base, kKeepSeen)) ', ''),
    ('purge', HOOKS, 'if (Load(base, kWaiting + 8) != 256) {', 'if (false) {'),
    ('objects', NAMES, 'if (!~skip) return count;', ''),
    ('objects', NAMES, 'for (++index; index < count', 'for (; index < count'),
    ('names', NAMES, "|| n == 1)) {", ")) {"),
    ('names', NAMES, 'number = v + 1;', 'number = v;'),
    ('names', NAMES, 'answer == kFound && plain)', 'answer == kFound)'),
    ('names', NAMES, 'if (uint32_t(k >> 32) == text) {', 'if (uint32_t(k)) {'),
    ('names', NAMES, 'int32_t(GuestU32(base, entry) << 7) >> 7', 'int32_t(GuestU32(base, entry) + 1)'),
    ('copies', HOOKS, 'to > from && to - from < bytes', 'false'),
    ('copies', HOOKS, 'At(base, from), bytes);', 'At(base, from), bytes & ~1u);'),
    ('copies', HOOKS, 'At(base, ctx.r4.u32), ctx.r5.u32);', 'At(base, ctx.r4.u32), ctx.r5.u32 + 1);'),
    ('copies', HOOKS, 'int(ctx.r4.u32 & 0xFF), ctx.r5.u32)', '0, ctx.r5.u32)'),
    ('copies', HOOKS, '  return base + va;\n', '  return base + va + (va >= 0xE0000000u ? 0x1000u : 0u);\n'),
    ('bones', BONES, 'bone <= firsts', 'bone < firsts'),
    ('bones', BONES, 'if (!base[visible + bone])', 'if (false)'),
    ('bones', BONES, '(wx + yz) * s', '(wx - yz) * s'),
    ('bones', BONES, 'at >= 0 && at < spaces', 'at >= 0'),
    ('bones', BONES, '? 1 : 0; round >= 0', '? 0 : 0; round >= 0'),
    ('bones', BONE_HOOKS, 'ctx.r7.u64 = for_controllers', 'ctx.r7.u64 = 0'),
)


def one(m):
    part, name, there, instead = m
    with tempfile.TemporaryDirectory() as t:
        shutil.copytree(os.path.join(ROOT, 'app/me2nx_src'), os.path.join(t, 'app/me2nx_src'))
        shutil.copytree(os.path.join(ROOT, 'tools/tests/native_cpu'), os.path.join(t, 'tools/tests/native_cpu'))
        for f in ('ppc_mini.py', 'me2nx_listing_index.py'): shutil.copy(os.path.join(ROOT, 'tools', f), os.path.join(t, 'tools'))
        os.symlink(os.path.join(ROOT, 'out'), os.path.join(t, 'out'))   # the listing, for the vector instructions
        os.symlink(os.path.join(ROOT, 'app/generated'), os.path.join(t, 'app/generated'))
        os.symlink(os.path.join(ROOT, 'app/me2nx_overrides.toml'), os.path.join(t, 'app/me2nx_overrides.toml'))
        p = os.path.join(t, 'app/me2nx_src', name)
        with open(p) as f: s = f.read()
        if s.count(there) != 1: return f'{s.count(there)} times in the source'
        with open(p, 'w') as f: f.write(s.replace(there, instead))
        r = subprocess.run([sys.executable, os.path.join(t, 'tools/tests/native_cpu/native_test.py'), '--image', os.path.abspath(A.image),
                            '--only', part, '--seconds', str(A.seconds)], capture_output=True, text=True)
        if 'error:' in r.stderr: return 'does not compile'
        return 'found' if r.returncode else 'NOT FOUND'


MISTAKES = [m for m in MISTAKES if A.only in ('', m[0])]
with ThreadPoolExecutor(5) as e: answers = list(e.map(one, MISTAKES))
for m, a in zip(MISTAKES, answers): print(f'{a:10} {m[0]:8} {m[2][:70]}')
sys.exit(any(a != 'found' for a in answers))
