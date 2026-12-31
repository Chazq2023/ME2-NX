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
ap.add_argument('--only', default='', help='one part: gc, purge, packer, objects, names, properties, copies')
A = ap.parse_args()
PROPS = 'me2nx_property_names.h'
GC, PACK, NAMES, HOOKS = 'me2nx_gc_mark.h', 'me2nx_rect_packer.h', 'me2nx_object_names.h', 'me2nx_native_cpu.cpp'
MISTAKES = (   # part, file, what is there, what is put in its place
    ('gc', GC, 'r.kind != 2 && (p->L8', '(p->L8'),
    ('gc', GC, 'p->S32(r.slot + 8, 0);', ''),
    ('gc', GC, 'depth < 8 ? PendingKill(owner, depth + 1) : -1', '0'),
    ('gc', GC, 'obj <= p->g_.permanent_high', 'obj < p->g_.permanent_low'),
    ('gc', GC, 'returns = (p->L32(tokens + (to - 1) * 4) >> 24) - (skip >> 24);', 'returns = 0;'),
    ('gc', HOOKS, 'if (Load(base, kPurging) || Load(base, kToPurge)) purge();', 'if (Load(base, kToPurge)) purge();'),
    ('gc', HOOKS, 'Store(base, kObjectsSeen, counts.seen);', 'Store(base, kObjectsSeen, counts.seen + 1);'),
    ('purge', HOOKS, 'if (Load(base, obj + 4) != 0xFFFFFFFFu && !(flags & 0x10000)) {', 'if (!(flags & 0x10000)) {'),
    ('purge', HOOKS, '(flags & ~0x20u) | 0x10000', 'flags | 0x10000'),
    ('purge', HOOKS, 'if (next) Store(base, kPurgeIndex, uint32_t(++index));', 'Store(base, kPurgeIndex, uint32_t(++index));'),
    ('purge', HOOKS, 'Store(base, kFreeingFlagged, before);', ''),
    ('purge', HOOKS, 'Store(base, kPurgeIndex, Load(base, kFirstCollected));', 'Store(base, kPurgeIndex, 0);'),
    ('purge', HOOKS, 'if (Load(base, kKeepSeen)) ', ''),
    ('packer', PACK, 'if (low >= std::min(', 'if (low > std::min('),
    ('packer', PACK, 'ax < r.x2 && ay >= r.y1', 'ax <= r.x2 && ay >= r.y1'),
    ('packer', PACK, 'return Free({r.x1, Sum(r.x1, s.w), r.y2, Sum(r.y2, s.h)}) ||', 'return'),
    ('packer', PACK, 'Free({r.x2, Sum(r.x2, s.w), r.y1, Sum(r.y1, s.h)});', 'false;'),
    ('packer', PACK, 'if (s.w <= w && s.h <= h) return false;', 'if (s.w <= w || s.h <= h) return false;'),
    ('objects', HOOKS, '1ull << 42 : 0', '0ull : 0'),
    ('objects', NAMES, 'for (++index; index < count', 'for (; index < count'),
    ('names', NAMES, "|| n == 1)) {", ")) {"),
    ('names', NAMES, 'if (c == 255) return 159;', ''),
    ('names', NAMES, 'number = v + 1;', 'number = v;'),
    ('names', NAMES, 'answer == kFound && plain)', 'answer == kFound)'),
    ('names', NAMES, 'if (uint32_t(k >> 32) == text) {', 'if (uint32_t(k)) {'),
    ('properties', HOOKS, '8 * first, c.names.data()', '0, c.names.data()'),
    ('properties', HOOKS, 'base + Load(base, out) + 8 * before', 'base + Load(base, out)'),
    ('properties', PROPS, 'c.index != now.index || ', ''),
    ('properties', PROPS, 'c.parent != now.parent || ', ''),
    ('properties', PROPS, ' || c.count != now.count || c.hash != now.hash', ''),
    ('copies', HOOKS, 'to > from && to - from < bytes', 'false'),
    ('copies', HOOKS, 'to > from && to - from < bytes', 'to > from && to - from + 1 < bytes'),
    ('copies', HOOKS, 'At(base, from), bytes);', 'At(base, from), bytes & ~1u);'),
    ('copies', HOOKS, 'At(base, ctx.r4.u32), ctx.r5.u32);', 'At(base, ctx.r4.u32), ctx.r5.u32 + 1);'),
    ('copies', HOOKS, 'int(ctx.r4.u32 & 0xFF), ctx.r5.u32)', '0, ctx.r5.u32)'),
    ('copies', HOOKS, '  return base + va;\n', '  return base + va + (va >= 0xE0000000u ? 0x1000u : 0u);\n'),
)


def one(m):
    part, name, there, instead = m
    with tempfile.TemporaryDirectory() as t:
        shutil.copytree(os.path.join(ROOT, 'app/me2nx_src'), os.path.join(t, 'app/me2nx_src'))
        shutil.copytree(os.path.join(ROOT, 'tools/tests/native_cpu'), os.path.join(t, 'tools/tests/native_cpu'))
        shutil.copy(os.path.join(ROOT, 'tools/ppc_mini.py'), os.path.join(t, 'tools'))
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
