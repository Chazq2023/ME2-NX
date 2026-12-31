"""Index of the generated listings: every guest function's PowerPC instructions, taken from the comments the codegen
writes above each translated instruction (app/generated/default/*_recomp.*.cpp), cached in out/listing_index.pkl.

  from me1_listing_index import load
  funcs = load()                  # {address: [(instruction address, "lwz r11,10896(r3)"), ...]}

  python3 tools/me1_listing_index.py [--rebuild]         # (re)builds the cache and prints its size
  python3 tools/me1_listing_index.py --grep REGEX [--range 0x82D90000:0x82DB0000]
  python3 tools/me1_listing_index.py --dump 0x82D9E780

The instruction addresses are counted from the function start (one comment per instruction, in order) and set again
at every `loc_XXXXXXXX:` label. The codegen writes some blocks twice (a loop's header again after its back branch),
which puts the count out of step until the next label: every instruction is checked against the image's word
(tools/ppc_mini.py: the primary opcode, and branch targets), and the ones after a mismatch are dropped until the next
label. The cache is rebuilt when a listing is newer.
"""
import argparse
import os
import pickle
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, 'app', 'generated', 'default')
CACHE = os.path.join(ROOT, 'out', 'listing_index.pkl')
IMAGE = os.path.join(ROOT, 'out', 'default_image.bin')
BASE = 0x82000000
FUNC = re.compile(r'^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\) \{', re.M)
LABEL = re.compile(r'^loc_([0-9A-F]{8}):')
INSN = re.compile(r'^\t// ([a-z][a-z0-9.+-]*(?: .*?)?)\s*$')
TARGET = re.compile(r'0x([0-9a-fA-F]{8})$')
# Mnemonics whose primary opcode is certain (aliases included); others are not checked.
PRIMARY = {
    'mulli': 7, 'cmplwi': 10, 'cmpldi': 10, 'cmpwi': 11, 'cmpdi': 11, 'addi': 14, 'li': 14, 'subi': 14,
    'addis': 15, 'lis': 15, 'b': 18, 'bl': 18, 'rlwimi': 20, 'inslwi': 20, 'insrwi': 20, 'rlwinm': 21,
    'clrlwi': 21, 'slwi': 21, 'srwi': 21, 'rotlwi': 21, 'extrwi': 21, 'extlwi': 21, 'clrrwi': 21, 'clrlslwi': 21,
    'ori': 24, 'nop': 24, 'oris': 25, 'xori': 26, 'xoris': 27, 'andi.': 28, 'andis.': 29, 'lwz': 32, 'lwzu': 33,
    'lbz': 34, 'lbzu': 35, 'stw': 36, 'stwu': 37, 'stb': 38, 'stbu': 39, 'lhz': 40, 'lhzu': 41, 'lha': 42,
    'lhau': 43, 'sth': 44, 'sthu': 45, 'lmw': 46, 'stmw': 47, 'lfs': 48, 'lfsu': 49, 'lfd': 50, 'lfdu': 51,
    'stfs': 52, 'stfsu': 53, 'stfd': 54, 'stfdu': 55, 'ld': 58, 'ldu': 58, 'lwa': 58, 'std': 62, 'stdu': 62,
}


def _sources():
    return sorted(os.path.join(GEN, f) for f in os.listdir(GEN) if re.match(r'.*_recomp\.\d+\.cpp$', f))


def _agrees(image, pc, text):
    """False when the listing's instruction cannot be the image's word at pc."""
    offset = pc - BASE
    if not 0 <= offset <= len(image) - 4:
        return False
    word = int.from_bytes(image[offset:offset + 4], 'big')
    mnemonic = text.split()[0]
    expected = PRIMARY.get(mnemonic)
    if expected is not None and word >> 26 != expected:
        return False
    m = TARGET.search(text)
    if m and word >> 26 in (16, 18):
        disp = word & (0x03FFFFFC if word >> 26 == 18 else 0xFFFC)
        sign = 0x02000000 if word >> 26 == 18 else 0x8000
        if disp & sign:
            disp -= sign << 1
        target = disp if word & 2 else pc + disp
        return target & 0xFFFFFFFF == int(m.group(1), 16)
    return True


def build():
    image = open(IMAGE, 'rb').read()
    funcs = {}
    for path in _sources():
        current, pc, synced = None, 0, False
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = FUNC.match(line)
                if m:
                    pc = int(m.group(1), 16)
                    current, synced = funcs.setdefault(pc, []), True
                    continue
                if current is None:
                    continue
                m = LABEL.match(line)
                if m:
                    pc, synced = int(m.group(1), 16), True
                    continue
                m = INSN.match(line)
                if m:
                    if synced and not _agrees(image, pc, m.group(1)):
                        synced = False
                    if synced:
                        current.append((pc, m.group(1)))
                    pc += 4
    for listing in funcs.values():
        listing.sort()
        # A label can come back to code already listed (a duplicated block): keep one entry per address.
        listing[:] = [entry for i, entry in enumerate(listing) if i == 0 or entry[0] != listing[i - 1][0]]
    os.makedirs(os.path.dirname(CACHE), exist_ok=True)
    with open(CACHE, 'wb') as f:
        pickle.dump(funcs, f, protocol=pickle.HIGHEST_PROTOCOL)
    return funcs


def load(rebuild=False):
    sources = _sources()
    if not rebuild and os.path.exists(CACHE):
        newest = max(os.path.getmtime(p) for p in sources)
        if os.path.getmtime(CACHE) >= newest:
            with open(CACHE, 'rb') as f:
                return pickle.load(f)
    return build()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--rebuild', action='store_true')
    ap.add_argument('--grep', help='regular expression matched against each instruction')
    ap.add_argument('--range', help='lo:hi function addresses to search')
    ap.add_argument('--dump', help='print one function')
    args = ap.parse_args()
    funcs = load(args.rebuild)
    if args.dump:
        addr = int(args.dump, 16)
        for pc, text in funcs.get(addr, []):
            print(f'{pc:08X}  {text}')
        return
    if args.grep:
        lo, hi = 0, 1 << 32
        if args.range:
            lo, hi = (int(x, 16) for x in args.range.split(':'))
        pattern = re.compile(args.grep)
        for addr in sorted(funcs):
            if lo <= addr < hi:
                for pc, text in funcs[addr]:
                    if pattern.search(text):
                        print(f'sub_{addr:08X}  {pc:08X}  {text}')
        return
    print(f'{len(funcs)} functions, {sum(len(v) for v in funcs.values())} instructions', file=sys.stderr)


if __name__ == '__main__':
    main()
