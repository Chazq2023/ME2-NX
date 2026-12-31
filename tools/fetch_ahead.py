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

# An actor's lines the loops read: +0 its class's functions, +8 flags, +60, +76, +80 its lists of components, +108, +132,
# +140, +148. Six ahead: the actor; four ahead: its list of components; two ahead: the first two components, whose +52,
# +80, +84 (flags, class) and +212 (when it ticked last) are read.
ACTORS = ('const uint32_t list = {LIST}, n = {COUNT}, i = {INDEX}; '
          'const uint32_t a = REX_LOAD_U32(list + 4 * AT(i, 6, n)); FETCH(a); FETCH(a + 64); FETCH(a + 128); '
          'const uint32_t b = REX_LOAD_U32(list + 4 * AT(i, 4, n)), b1 = SAFE(b, {OTHER}), h = REX_LOAD_U32(b1 + 76); FETCH(h); '
          'const uint32_t c = REX_LOAD_U32(list + 4 * AT(i, 2, n)), c1 = SAFE(c, {OTHER}); '
          'const uint32_t d0 = REX_LOAD_U32(c1 + 76), d = OF(c, d0), d1 = SAFE(d, {OTHER}), m = REX_LOAD_U32(c1 + 80); '
          'const uint32_t e = REX_LOAD_U32(d1), f = REX_LOAD_U32(d1 + (4u & uint32_t((1 - int32_t(m)) >> 31))); '
          'FETCH(e + 80); FETCH(e + 212); FETCH(f + 80); FETCH(f + 212);')

# The second list of components of an actor (+60, +64), which AActor::UpdateComponents goes through.
UPDATED = ('const uint32_t world = REX_LOAD_U32(0x82EAEA94u), level = REX_LOAD_U32(REX_LOAD_U32(world + 72) + '
           '4 * REX_LOAD_U32({r1}.u32 + 148)), list = REX_LOAD_U32(level + 60), n = REX_LOAD_U32(level + 64), '
           'i = REX_LOAD_U32({r1}.u32 + 144); '
           'const uint32_t b = REX_LOAD_U32(list + 4 * AT(i, 4, n)), b1 = SAFE(b, level), h = REX_LOAD_U32(b1 + 60); FETCH(h); '
           'const uint32_t c = REX_LOAD_U32(list + 4 * AT(i, 2, n)), c1 = SAFE(c, level); '
           'const uint32_t d0 = REX_LOAD_U32(c1 + 60), d = OF(c, d0), d1 = SAFE(d, level), m = REX_LOAD_U32(c1 + 64); '
           'const uint32_t e = REX_LOAD_U32(d1), f = REX_LOAD_U32(d1 + (4u & uint32_t((1 - int32_t(m)) >> 31))); '
           'FETCH(e); FETCH(e + 80); FETCH(f); FETCH(f + 80);')


def ticked(offset):
    """The world's lists of components that tick by themselves: the list at +offset of r24, its length behind it."""
    return (f'const uint32_t list = REX_LOAD_U32({{r24}}.u32 + {offset}), n = REX_LOAD_U32({{r24}}.u32 + {offset + 4}); '
            'const uint32_t i = {r30}.u32, a = REX_LOAD_U32(list + 4 * AT(i, 2, n)); FETCH(a); FETCH(a + 80); FETCH(a + 212);')


# function, label of the block (None: from its start), the instruction the statement follows, the statement
PLACES = [
    # The actors' iterator, operator++, where it has found the next one: r11 the level, r10 its list, r5 the index * 4.
    ('8225CA80', '8225CB58', 'lwz r10,60(r11)',
     ACTORS.replace('{LIST}', '{r10}.u32').replace('{COUNT}', 'REX_LOAD_U32({r11}.u32 + 64)')
     .replace('{INDEX}', '({r5}.u32 >> 2)').replace('{OTHER}', '{r11}.u32')),
    # UWorld::Tick: the loop that updates the components of every actor; its iterator is at r1 + 144.
    ('82485D60', '824866EC', 'lwz r29,160(r1)', UPDATED),
    # and its three loops over the components that tick by themselves.
    ('82485D60', '824861C4', 'lwz r11,12(r24)', ticked(12)),
    ('82485D60', '82486278', 'lwz r11,36(r24)', ticked(36)),
    ('82485D60', '82486844', 'lwz r11,68(r24)', ticked(68)),
    # AActor::UpdateComponents: from the third component on.
    ('823EBBC0', '823EBC34', 'lwz r11,60(r31)',
     'const uint32_t n = REX_LOAD_U32({r31}.u32 + 64), i = {r29}.u32; '
     'const uint32_t a = REX_LOAD_U32({r11}.u32 + 4 * AT(i, 2, n)); FETCH(a); FETCH(a + 80);'),
    # One actor's tick: from the third component on.
    ('82484D20', '82484D7C', 'lwz r11,76(r30)',
     'const uint32_t n = REX_LOAD_U32({r30}.u32 + 80), i = {r31}.u32 >> 2; '
     'const uint32_t a = REX_LOAD_U32({r11}.u32 + 4 * AT(i, 2, n)); FETCH(a + 80); FETCH(a + 212);'),
    # USkeletalMeshComponent::Tick (~400 a frame): the component is 1.2 KB and its fields lie all over it.
    ('824C1058', None, 'cmplwi cr6,r31,0',
     'const uint32_t a = {r31}.u32; FETCH(a); FETCH(a + 384); FETCH(a + 608); FETCH(a + 660); FETCH(a + 720); '
     'FETCH(a + 816); FETCH(a + 868); FETCH(a + 1080); FETCH(a + 1140);'),
    # The streaming textures, a linked list (+0 the texture, +4 the next): the next two.
    ('82300C70', '82301064', 'lwz r10,4(r10)',
     'const uint32_t p = {r10}.u32, p1 = SAFE(p, {r28}.u32), a = REX_LOAD_U32(p1), q0 = REX_LOAD_U32(p1 + 4), '
     'q = OF(p, q0), q1 = SAFE(q, {r28}.u32), b = REX_LOAD_U32(q1); FETCH(a + 60); FETCH(a + 212); FETCH(b + 60); FETCH(b + 212); '
     'FETCH(b + 260);'),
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
