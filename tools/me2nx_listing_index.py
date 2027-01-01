"""Every guest function's PowerPC instructions, read from the image (out/default_image.bin, tools/mac/codegen.sh dumps it at
its start) with the SDK's own disassembler (tools/ppc_listing.c). ME1-NX's version read the comments of the generated
code; this one needs no generated code and has every instruction. Cached in out/listing_index.pkl.

  from me2nx_listing_index import load
  funcs = load()                  # {address: [(instruction address, "lwz r11,10896(r3)"), ...]}

  python3 tools/me2nx_listing_index.py [--rebuild]       # (re)builds the cache and prints its size
  python3 tools/me2nx_listing_index.py --grep REGEX [--range 0x82D90000:0x82DB0000]
  python3 tools/me2nx_listing_index.py --dump 0x82D9E780 [0x...]
  python3 tools/me2nx_listing_index.py --callers 0x82D9E780

A function begins at every .pdata entry, every `bl` target, every entry of app/me2nx_overrides.toml and, when there is
generated code, everything it registered; it goes on to the next beginning. The cache is made again when the image, the
overrides or the generated register file is newer.
"""
import argparse
import os
import pickle
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.join(ROOT, 'out', 'listing_index.pkl')
IMAGE = os.path.join(ROOT, 'out', 'default_image.bin')
OVERRIDES = os.path.join(ROOT, 'app', 'me2nx_overrides.toml')
REGISTER = os.path.join(ROOT, 'app', 'generated', 'default', 'sa2_register.cpp')
DISASM = os.path.join(ROOT, 'sdk', 'thirdparty', 'disasm')
TOOL = os.path.join(ROOT, 'out', 'tools', 'ppc_listing')
BASE = 0x82000000


def sections(image):
    pe = struct.unpack_from('<I', image, 0x3C)[0]
    count, optional = struct.unpack_from('<H', image, pe + 6)[0], struct.unpack_from('<H', image, pe + 20)[0]
    out = {}
    for i in range(count):
        raw = image[pe + 24 + optional + i * 40:][:40]
        vsize, va = struct.unpack_from('<II', raw, 8)
        out[raw[:8].rstrip(b'\0').decode('ascii', 'replace')] = (BASE + va, BASE + va + vsize)
    return out


def pdata(image):
    """[(start, end)]: the functions with a .pdata entry (length in instructions in bits 8 to 29 of the second word)."""
    lo, hi = sections(image)['.pdata']
    rows = []
    for at in range(lo - BASE, hi - BASE - 7, 8):
        start, info = struct.unpack_from('>II', image, at)
        if start:
            rows.append((start, start + ((info >> 8) & 0x3FFFFF) * 4))
    return rows


def _tool():
    source = os.path.join(ROOT, 'tools', 'ppc_listing.c')
    if not os.path.exists(TOOL) or os.path.getmtime(TOOL) < os.path.getmtime(source):
        os.makedirs(os.path.dirname(TOOL), exist_ok=True)
        subprocess.check_call(['cc', '-O2', '-w', '-I' + DISASM, '-o', TOOL, source,
                               os.path.join(DISASM, 'ppc-dis.c'), os.path.join(DISASM, 'disasm.c')])
    return TOOL


def build():
    image = open(IMAGE, 'rb').read()
    tool, code = _tool(), [r for n, r in sections(image).items() if n in ('.text', 'BINK')]
    slices = []
    for lo, hi in code:
        step = 0x80000
        slices += [(a, min(a + step, hi & ~3)) for a in range(lo, hi & ~3, step)]

    def listing(part):
        text = subprocess.run([tool, IMAGE, f'{BASE:x}', f'{part[0]:x}', f'{part[1]:x}'], capture_output=True, check=True,
                              text=True).stdout
        return [(int(line[:8], 16), line[9:]) for line in text.splitlines()]

    with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) - 2)) as pool:
        lines = [row for part in pool.map(listing, slices) for row in part]
    starts = {lo for lo, _ in code} | {s for s, _ in pdata(image)}
    starts |= {int(t[5:], 16) for _, t in lines if t.startswith('bl 0x')}
    for path, pattern in ((OVERRIDES, r'^"0x([0-9A-Fa-f]{8})"'), (REGISTER, r'SetFunction\(0x([0-9A-Fa-f]{8}),')):
        if os.path.exists(path):
            starts |= {int(m, 16) for m in re.findall(pattern, open(path).read(), re.M)}
    funcs, current = {}, None
    for pc, text in lines:
        if pc in starts:
            current = funcs.setdefault(pc, [])
        current.append((pc, text))
    with open(CACHE, 'wb') as f:
        pickle.dump(funcs, f, protocol=pickle.HIGHEST_PROTOCOL)
    return funcs


def load(rebuild=False):
    newest = max(os.path.getmtime(p) for p in (IMAGE, OVERRIDES, REGISTER, os.path.abspath(__file__)) if os.path.exists(p))
    if not rebuild and os.path.exists(CACHE) and os.path.getmtime(CACHE) >= newest:
        with open(CACHE, 'rb') as f:
            return pickle.load(f)
    return build()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--rebuild', action='store_true')
    ap.add_argument('--grep', help='regular expression matched against each instruction')
    ap.add_argument('--range', help='lo:hi function addresses to search')
    ap.add_argument('--dump', nargs='+', help='print functions')
    ap.add_argument('--callers', help='print the calls (and plain branches) to an address')
    args = ap.parse_args()
    funcs = load(args.rebuild)
    if args.dump:
        for addr in (int(a, 16) for a in args.dump):
            print(f'sub_{addr:08X}')
            for pc, text in funcs.get(addr, []):
                print(f'{pc:08X}  {text}')
        return
    if args.callers:
        args.grep = r'^bl? 0x%08x$' % int(args.callers, 16)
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
