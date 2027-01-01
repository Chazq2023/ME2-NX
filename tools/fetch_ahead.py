#!/usr/bin/env python3
"""Memory fetched ahead in the game's loops over its actors and components (post-codegen step, the last one).

ME1-NX (2026-12-30). In a fight the game's own thread has more to do than a frame lasts, and the samples of run 19 show
it waiting: some 60 single instructions, each the first look at an actor, a component or a list, held 25 % of its busy
time. Every frame the game walks through all actors several times (~750 on Eden Prime, two or three components each), and
each of them is a wait of 100 to 200 ns for the memory: the Xbox 360's processor had the same wait, but at 3.2 GHz more
work around it. The loops know what comes next, so the lines of the actors a few places ahead are asked for early.

Only prefetches are added, and the loads needed to know what to fetch, from lists the game itself reads in the same loop:
nothing the game computes changes. A statement is put at the end of an existing line and has no branch, so neither the line
numbers nor the control flow change and the PGO profile stays valid (tools/pgo_fit.py). Two things would lose it: a
comparison times a number, which GCC turns into a branch (hence the shifts), and __builtin_prefetch itself, which GCC 16
takes for a call that may not come back, until it is declared noexcept (in the pch).

  python3 tools/fetch_ahead.py [--gen app/generated/default] [--undo] [--check]
Idempotent. tools/post_codegen.py takes the statements out before its other steps and puts them back at the end.
"""
import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OPEN, CLOSE = ' /*ahead*/ {', '} /*ahead-end*/'
DECLARATION = 'extern "C" void __builtin_prefetch(const void*, ...) noexcept;  // tools/fetch_ahead.py\n'
STATEMENT = re.compile(re.escape(OPEN) + r'.*?' + re.escape(CLOSE))

# In the statements {rN} is the guest register under the name it has in the function.
# SAFE(a, b): the guest address a, or b where a is null, so that a field of it can be read; without a branch.
# OF(a, word): the word read there, or 0 where a is null (a word of b then, not a pointer). Every load that uses a pointer
# goes through one of the two: the list and its elements are what the game itself reads, a null among them included.
# AT(i, k, n): i + k when that is below n, else i, which must be a place of the list.
MACROS = (
    (re.compile(r'\bSAFE\((\w+), ([\w.]+)\)'), r'(\1 + (\2 & (0u - uint32_t(\1 == 0))))'),
    (re.compile(r'\bOF\((\w+), (\w+)\)'), r'(\2 & (0u - uint32_t(\1 != 0)))'),
    (re.compile(r'\bAT\((\w+), (\d+), (\w+)\)'), r'(\1 + (\2u & uint32_t((int32_t(\1) + \2 - int32_t(\3)) >> 31)))'),
    (re.compile(r'\bFETCH\(([^()]*)\)'), r'REX_PREFETCH(\1, 0)'),
)

# Mass Effect 2 (2026-12-31). An actor's lines the loops read: +0 its class's functions, +8 flags, +60 and +92 its two lists of
# components (+64, +96 how many), +88, +108, +128, +152, +160, +188. Six ahead: the actor; four ahead: its list of
# components; two ahead: the first two components, whose +0, +52 (class), +80 (flags), +84 and +88 are read.
ACTORS = ('const uint32_t list = {LIST}, n = {COUNT}, i = {INDEX}; '
          'const uint32_t a = REX_LOAD_U32(list + 4 * AT(i, 6, n)); FETCH(a); FETCH(a + 64); FETCH(a + 128); '
          'const uint32_t b = REX_LOAD_U32(list + 4 * AT(i, 4, n)), b1 = SAFE(b, {OTHER}), h = REX_LOAD_U32(b1 + 92); FETCH(h); '
          'const uint32_t c = REX_LOAD_U32(list + 4 * AT(i, 2, n)), c1 = SAFE(c, {OTHER}); '
          'const uint32_t d0 = REX_LOAD_U32(c1 + 92), d = OF(c, d0), d1 = SAFE(d, {OTHER}), m = REX_LOAD_U32(c1 + 96); '
          'const uint32_t e = REX_LOAD_U32(d1), f = REX_LOAD_U32(d1 + (4u & uint32_t((1 - int32_t(m)) >> 31))); '
          'FETCH(e); FETCH(e + 80); FETCH(f); FETCH(f + 80);')


def meshes(lists, visible, elements, index='r19'):
    """TStaticMeshDrawList::DrawVisible: a list of links (a drawing policy with the meshes drawn by it, a sparse array at
    +`elements`, whose elements begin with +0 the mesh's number, +4 the mesh), gone through whole for the few that are visible:
    five links ahead the link, three ahead its first element, one ahead that element's mesh, when its bit is set. `lists` holds
    the list's address (+0 the links, +4 how many), `visible` that of the bits (+0 the words, +4 how many), `index` 4 * the link."""
    return (f'const uint32_t list = {{r11}}.u32, n = REX_LOAD_U32({{{lists}}}.u32 + 4), i = {{{index}}}.u32 >> 2; '
            'const uint32_t a = REX_LOAD_U32(list + 4 * AT(i, 5, n)); FETCH(a); FETCH(a + 64); '
            f'const uint32_t b = REX_LOAD_U32(list + 4 * AT(i, 3, n)), b1 = REX_LOAD_U32(b + {elements}); FETCH(b1); '
            f'const uint32_t c = REX_LOAD_U32(list + 4 * AT(i, 1, n)), d = REX_LOAD_U32(c + {elements}), d1 = SAFE(d, c), '
            'id = REX_LOAD_U32(d1), e = REX_LOAD_U32(d1 + 4), m = OF(d, e); '
            f'const uint32_t v = REX_LOAD_U32({{{visible}}}.u32), v1 = SAFE(v, list), '
            f'words = (REX_LOAD_U32({{{visible}}}.u32 + 4) + 31) >> 5, w = id >> 5, '
            'bits = REX_LOAD_U32(v1 + 4 * (w & uint32_t(int32_t(w - words) >> 31))), p = m & (0u - ((bits >> (id & 31)) & 1)); '
            'FETCH(p); FETCH(p + 64); FETCH(p + 128); FETCH(p + 192); FETCH(p + 256);')


# The scene's primitives, 56 bytes each in one row (bounds, +0 the primitive's scene info, +4 its proxy), from
# TConstSetBitIterator (r25 the bits of the word still to do, r26 the one it is at, r24 the word's first index, r10 the index,
# r11 the row): two ahead the scene info and the proxy, one ahead the scene info's list of meshes (+20).
PRIMITIVES = (
    'const uint32_t at = {r10}.u32, first = {r24}.u32, q1 = {r25}.u32 & ~{r26}.u32, q2 = q1 & (q1 - 1); '
    'const uint32_t i1 = at + ((first + uint32_t(__builtin_ctz(q1 | 0x80000000u)) - at) & (0u - uint32_t(q1 != 0))), '
    'i2 = at + ((first + uint32_t(__builtin_ctz(q2 | 0x80000000u)) - at) & (0u - uint32_t(q2 != 0))); '
    'const uint32_t a = REX_LOAD_U32({r11}.u32 + 56 * i2), b = REX_LOAD_U32({r11}.u32 + 56 * i2 + 4), '
    'c = REX_LOAD_U32(REX_LOAD_U32({r11}.u32 + 56 * i1) + 20); FETCH(a); FETCH(b); FETCH(b + 128); FETCH(c);')

# function, label of the block (None: from its start), the instruction the statement follows, the statement
PLACES = [
    # The actors' iterator, operator++, where it has found the next one: r11 the level, r10 its list, r8 the index, r7 how many.
    ('82482850', '82482970', 'lwz r10,60(r11)',
     ACTORS.replace('{LIST}', '{r10}.u32').replace('{COUNT}', '{r7}.u32').replace('{INDEX}', '{r8}.u32')
     .replace('{OTHER}', '{r11}.u32')),
    # One actor's tick: from the third component on. (The game's own dcbt here fetches the list, not the components.)
    ('8247F098', '8247F0FC', 'lwz r10,92(r30)',
     'const uint32_t n = REX_LOAD_U32({r30}.u32 + 96), i = {r31}.u32 >> 2; '
     'const uint32_t a = REX_LOAD_U32({r10}.u32 + 4 * AT(i, 2, n)); FETCH(a); FETCH(a + 80);'),
    # UWorld::Tick: the components of every actor once more, after all have moved.
    ('8247FD68', '8248073C', 'lwz r11,92(r29)',
     'const uint32_t i = {r31}.u32 >> 2, n = i + {r30}.u32; '
     'const uint32_t a = REX_LOAD_U32({r11}.u32 + 4 * AT(i, 2, n)); FETCH(a); FETCH(a + 80);'),
    # AActor::UpdateComponents: from the third component on.
    ('825637B8', '825637F8', 'lwz r11,60(r31)',
     'const uint32_t n = REX_LOAD_U32({r31}.u32 + 64), i = {r27}.u32; '
     'const uint32_t a = REX_LOAD_U32({r11}.u32 + 4 * AT(i, 2, n)); FETCH(a); FETCH(a + 80);'),
    # A Scaleform movie's list of what is on the screen, advanced from the last to the first (+4 of each entry the object).
    ('82B9B610', '82B9B63C', 'lwz r11,0(r31)',
     'const uint32_t list = {r11}.u32, i = {r30}.u32; '
     'const uint32_t a = REX_LOAD_U32(list + 8 * (i - (2u & uint32_t((1 - int32_t(i)) >> 31))) + 4); FETCH(a); FETCH(a + 128);'),
    # The scene's drawing. Which primitives are in view:
    ('8269BED8', '8269BF38', 'lwz r11,0(r23)', PRIMITIVES),
    # and the lists of static meshes, of the depth pass and of the base pass (each kind of light map),
    ('826A0280', '826A02B8', 'lwzx r25,r19,r11', meshes('r20', 'r23', 28)),
    ('826A03D8', '826A0410', 'lwzx r25,r19,r11', meshes('r20', 'r23', 36)),
    ('826A0530', '826A0568', 'lwzx r25,r19,r11', meshes('r20', 'r23', 44)),
    ('826A0688', '826A06C0', 'lwzx r25,r19,r11', meshes('r20', 'r24', 44)),
    ('826A07E8', '826A0820', 'lwzx r25,r19,r11', meshes('r20', 'r24', 44)),
    ('826A0948', '826A0980', 'lwzx r25,r19,r11', meshes('r20', 'r24', 52)),
    ('826A0AA8', '826A0AE0', 'lwzx r25,r19,r11', meshes('r20', 'r24', 44)),
    ('826A0C08', '826A0C3C', 'lwzx r27,r14,r11', meshes('r15', 'r18', 44, 'r14')),
    # and of every light by its kind (without and with a shadow, with a light map).
    ('822E50F8', '822E5130', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('822E5650', '822E5684', 'lwzx r27,r14,r11', meshes('r15', 'r17', 40, 'r14')),
    ('822E5A40', '822E5A78', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('823292B8', '823292F0', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('823295B0', '823295E4', 'lwzx r27,r14,r11', meshes('r15', 'r17', 40, 'r14')),
    ('82329A68', '82329AA0', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('82341438', '82341470', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('823416D8', '8234170C', 'lwzx r27,r14,r11', meshes('r15', 'r17', 40, 'r14')),
    ('82341D00', '82341D38', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('82346BD0', '82346C08', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    ('82346F20', '82346F54', 'lwzx r27,r14,r11', meshes('r15', 'r17', 40, 'r14')),
    ('823473B0', '823473E8', 'lwzx r25,r19,r11', meshes('r20', 'r23', 40)),
    # FMallocXenon::Malloc: a run of free blocks is used up, the next one of its size is read by the next call.
    ('82852700', None, 'lwz r10,0(r10)', 'FETCH({r10}.u32);'),
]


def expand(text, name_of):
    text = re.sub(r'\{(r\d+)\}', lambda m: name_of(m.group(1)), text)
    for pattern, replacement in MACROS:
        text = pattern.sub(replacement, text)
    if re.search(r'\b(SAFE|FETCH|AT)\(|[{}]', text):
        sys.exit('fetch_ahead: not expanded: ' + text)
    return text


def register_names(body):
    leaf = set(re.findall(r'REX_LEAF_LOCAL\(PPCRegister, l_(r\d+), r\d+\);', body))
    local = set(re.findall(r'^\tPPCRegister (r\d+)\{\};', body, re.M))
    return lambda r: 'l_' + r if r in leaf else r if r in local else 'ctx.' + r


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--gen', default=os.path.join(ROOT, 'app', 'generated', 'default'))
    ap.add_argument('--undo', action='store_true')
    ap.add_argument('--check', action='store_true', help='fail when a file would change')
    args = ap.parse_args()
    wanted = {}
    for place in PLACES:
        wanted.setdefault('DEFINE_REX_FUNC(sub_%s) {' % place[0], []).append(place)
    found, changed = set(), {}
    path = os.path.join(args.gen, 'sa2_pch.h')
    old = open(path, encoding='utf-8', newline='').read()
    new = old.replace(DECLARATION, '')
    if not args.undo:
        at = new.index('#ifndef REX_PREFETCH\n')
        new = new[:at] + DECLARATION + new[at:]
    if new != old:
        changed[path] = new
    for path in sorted(glob.glob(os.path.join(args.gen, 'sa2_recomp.*.cpp'))):
        old = open(path, encoding='utf-8', newline='').read()
        if OPEN not in old and not any(head in old for head in wanted):
            continue
        new = STATEMENT.sub('', old)
        for head, places in wanted.items():
            start = new.find(head)
            if start < 0:
                continue
            end = new.index('\n}', start)
            body = new[start:end]
            name_of = register_names(body)
            for function, label, instruction, statement in places:
                at = body.index('\nloc_%s:' % label) if label else 0
                at = body.index('\n\t// %s\n' % instruction, at + 1) + len('\n\t// %s\n' % instruction)
                at = body.index('\n', at)
                if label and '\nloc_' in body[body.index('\nloc_%s:' % label) + 5:at]:
                    sys.exit(f'fetch_ahead: sub_{function}: {instruction} is not in the block {label}')
                if not args.undo:
                    body = body[:at] + OPEN + ' ' + expand(statement, name_of) + ' ' + CLOSE + body[at:]
                found.add((function, label, instruction))
            new = new[:start] + body + new[end:]
        if new != old:
            changed[path] = new
    missing = [p[:3] for p in PLACES if p[:3] not in found]
    if missing:
        sys.exit(f'fetch_ahead: not found: {missing}')
    if not args.check:
        for path, new in changed.items():
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(new)
    print(f'fetch_ahead: {len(PLACES)} places {"taken out" if args.undo else "in"}, {len(changed)} files '
          f'{"would change" if args.check else "changed"} {" ".join(os.path.basename(c) for c in changed)}')
    return 1 if args.check and changed else 0


if __name__ == '__main__':
    sys.exit(main())
