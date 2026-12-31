"""Finds guest functions the codegen never registered because only a pointer reaches them, and prints them as
[functions] overrides.

How they hide: MSVC gives every function with a stack frame a .pdata entry (start, length), but a leaf with no frame
gets none. Static discovery finds the leaf if something calls it with `bl`; one reached only through a pointer
(a vtable slot, a sort comparator built with lis/addi) is taken for more code of the function before it. At run time
the pointer call lands mid-function and the SDK stops with "Call to invalid or unregistered function at guest
address X". DAO run 2 (2026-12-28): 0x82F1C5A0, a comparator after sub_82F1C438, whose .pdata length ends exactly
there. Run 3: 0x82AC5F40, a vtable method after another frameless leaf that ends in bctr.

The check:
 1. The code of .text that no .pdata function covers (a function with an exception handler, flag bit 31, is preceded
    by two data words, the handler and its table: not code) is split into pieces by linear sweep: a piece ends at an
    unconditional blr / b / bctr that no branch from earlier in the piece jumps past. Zero padding is skipped.
 2. A piece start that is not a registered function is reported only when its address is taken:
    - "vtable": a big-endian word in a data section, in a run of code pointers that also holds a registered
      function (a vtable or a function pointer table; a switch's jump table holds no function starts), or
    - "lis": a lis + addi/ori pair in the code whose result is not then added to an index and jumped to (a switch
      whose cases follow a computed bctr, e.g. 0x822166E8: lis r12 / addi / add r12,r12,r0 / mtctr / bctr).
    A piece with no reference cannot be reached through a pointer, and may be a switch case: it is left out.

  python3 tools/find_missed_entries.py [--image out/default_image.bin] [--gen app/generated/default]
      [--overrides app/me2nx_overrides.toml] [--toml] [--all]

--no-gen works without generated code (the first codegen passes of a new game): the registered functions are taken to be
.pdata's and every `bl` target. It reports more than the codegen misses, because the codegen finds some leaves itself.
--toml prints override lines, leaving out addresses me2nx_overrides.toml already has. --all also lists the pieces
with no reference (not for the overrides).
"""
import argparse
import bisect
import os
import re
import struct
import sys

BASE = 0x82000000


def sections(data):
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    count = struct.unpack_from('<H', data, pe + 6)[0]
    optional = struct.unpack_from('<H', data, pe + 20)[0]
    table = pe + 24 + optional
    out = {}
    for i in range(count):
        raw = data[table + i * 40:table + i * 40 + 40]
        name = raw[:8].rstrip(b'\0').decode('ascii', 'replace')
        vsize, va = struct.unpack_from('<II', raw, 8)
        out[name] = (BASE + va, BASE + va + vsize)
    return out


def registered(gen):
    starts = set()
    pattern = re.compile(r'SetFunction\(0x([0-9A-Fa-f]{8}),')
    with open(os.path.join(gen, 'sa2_register.cpp')) as f:
        for line in f:
            m = pattern.search(line)
            if m:
                starts.add(int(m.group(1), 16))
    return starts


def from_image(img, secs):
    """The starts static discovery is sure of, without generated code: .pdata's and every `bl` target."""
    word = lambda a: struct.unpack_from('>I', img, a - BASE)[0]
    text_lo, text_hi = secs['.text']
    starts = {b for b in (word(a) for a in range(secs['.pdata'][0], secs['.pdata'][1], 8)) if b}
    for a in range(text_lo, text_hi, 4):
        w = word(a)
        if w >> 26 == 18 and w & 3 == 1:
            li = w & 0x03FFFFFC
            target = (a + (li - 0x04000000 if li & 0x02000000 else li)) & 0xFFFFFFFF
            if text_lo <= target < text_hi:
                starts.add(target)
    return starts


def branch(word, addr):
    """(kind, target): kind is 'b' (unconditional, not linking), 'bc' (conditional, not linking), 'ret' (blr/bctr
    without link, unconditional) or None. target is None for ret."""
    op = word >> 26
    if op == 18:  # b / bl / ba
        if word & 1:
            return None, None  # bl: the call returns
        li = word & 0x03FFFFFC
        if li & 0x02000000:
            li -= 0x04000000
        return 'b', (li if word & 2 else addr + li) & 0xFFFFFFFF
    if op == 16:  # bc
        if word & 1:
            return None, None
        bd = word & 0xFFFC
        if bd & 0x8000:
            bd -= 0x10000
        bo = (word >> 21) & 0x1F
        target = (bd if word & 2 else addr + bd) & 0xFFFFFFFF
        return ('b' if (bo & 0x14) == 0x14 else 'bc'), target
    if op == 19:
        xo = (word >> 1) & 0x3FF
        if xo in (16, 528) and not (word & 1):  # bclr / bcctr without link
            bo = (word >> 21) & 0x1F
            return ('ret' if (bo & 0x14) == 0x14 else 'bc'), None
    return None, None


def split_gap(img, start, stop):
    """Piece starts in [start, stop)."""
    word = lambda a: struct.unpack_from('>I', img, a - BASE)[0]
    pieces = []
    a = start
    while a < stop:
        while a < stop and word(a) == 0:
            a += 4
        if a >= stop:
            break
        pieces.append(a)
        reach = a
        while a < stop:
            kind, target = branch(word(a), a)
            if target is not None and a < target < stop:
                reach = max(reach, target)
            a += 4
            if kind in ('b', 'ret') and reach < a:
                break
    return pieces


def is_jump_base(word, addr, reg, limit=8):
    """Whether the address just built in `reg` at `addr` is added to something, or indexed for a load, and moved to CTR
    within a few instructions: a computed switch jump or a table of its targets, not a function pointer."""
    added = None
    for a in range(addr + 4, addr + 4 * (limit + 1), 4):
        w = word(a)
        op, xo = w >> 26, (w >> 1) & 0x3FF
        rd, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        if op == 31 and xo in (266, 23) and reg in (ra, rb):  # add, lwzx
            added = rd
        elif op == 31 and xo == 467 and ((w >> 11) & 0x3FF) == 0x120 and rd in (reg, added):  # mtctr
            return added is not None
    return False


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--image', default=os.path.join(root, 'out', 'default_image.bin'))
    ap.add_argument('--gen', default=os.path.join(root, 'app', 'generated', 'default'))
    ap.add_argument('--overrides', default=os.path.join(root, 'app', 'me2nx_overrides.toml'))
    ap.add_argument('--toml', action='store_true')
    ap.add_argument('--no-gen', action='store_true')
    ap.add_argument('--all', action='store_true')
    args = ap.parse_args()

    img = open(args.image, 'rb').read()
    end_of_image = BASE + len(img)
    word = lambda a: struct.unpack_from('>I', img, a - BASE)[0]
    secs = sections(img)
    text_lo, text_hi = secs['.text']
    pdata_lo, pdata_hi = secs['.pdata']
    starts = from_image(img, secs) if args.no_gen else registered(args.gen)
    ordered = sorted(starts)
    known = set()
    if os.path.exists(args.overrides):
        known = {int(x, 16) for x in re.findall(r'"0x([0-9A-Fa-f]{8})"\s*=', open(args.overrides).read())}

    # 1. Pieces of the code no .pdata function covers.
    covered = []
    for off in range(pdata_lo - BASE, pdata_hi - BASE, 8):
        begin, info = struct.unpack_from('>II', img, off)
        if begin:
            covered.append((begin - 8 if info >> 31 else begin, begin + ((info >> 8) & 0x3FFFFF) * 4))
    covered.sort()
    pieces, cur = [], text_lo
    for lo, hi in covered + [(text_hi, text_hi)]:
        if lo > cur:
            pieces += split_gap(img, cur, lo)
        cur = max(cur, hi)
    missed = {p for p in pieces if p not in starts}

    # 2. Which of them have their address taken.
    why = {}
    in_text = lambda v: text_lo <= v < text_hi
    for name, (lo, hi) in secs.items():
        if name in ('.text', '.pdata', '.reloc', 'BINK'):
            continue
        for a in range(lo, min(hi, end_of_image) - 3, 4):
            v = word(a)
            if v not in missed or v in why:
                continue
            first, last = a, a
            while in_text(word(first - 4)):
                first -= 4
            while last + 4 < end_of_image and in_text(word(last + 4)):
                last += 4
            if any(word(x) in starts for x in range(first, last + 4, 4)):
                why[v] = f'vtable: pointer at 0x{a:08X}'
    high = {}
    for a in range(text_lo, text_hi, 4):
        w = word(a)
        op = w >> 26
        if op == 15 and ((w >> 16) & 31) == 0:  # lis
            high[(w >> 21) & 31] = ((w & 0xFFFF) << 16, a)
        elif op in (14, 24):  # addi / ori
            ra, rd = (w >> 16) & 31, (w >> 21) & 31
            if ra in high and a - high[ra][1] < 1024:
                low = w & 0xFFFF
                if op == 14 and low & 0x8000:
                    low -= 0x10000
                v = (high[ra][0] + low) & 0xFFFFFFFF
                if v in missed and v not in why and not is_jump_base(word, a, rd):
                    why[v] = f'lis: address built at 0x{a:08X}'

    found = sorted(why)
    new = [p for p in found if p not in known]
    print(f'# {len(starts)} registered functions; {len(pieces)} pieces outside .pdata, {len(missed)} not registered; '
          f'{len(found)} with their address taken ({len(found) - len(new)} already in the overrides)', file=sys.stderr)
    owner = lambda p: ordered[bisect.bisect_right(ordered, p) - 1]
    if args.toml:
        for p in new:
            print(f'"0x{p:08X}" = {{ name = "sub_{p:08X}" }}  # {why[p]}; folded into sub_{owner(p):08X}')
        return
    for p in found:
        print(f'0x{p:08X}  {why[p]}; folded into sub_{owner(p):08X}')
    if args.all:
        for p in sorted(missed - set(why)):
            print(f'0x{p:08X}  no reference (left out); inside sub_{owner(p):08X}')


if __name__ == '__main__':
    main()
