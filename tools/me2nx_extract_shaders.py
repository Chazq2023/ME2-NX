"""Extracts Mass Effect 2's shaders from the game's packages into the dump layout the shader build reads
(tools/mac/build_shaders.sh): one file per shader, named as the runtime names a dump, {vs|ps}_{XXH3-64 of the container,
16 hex digits}.bin, plus index.tsv.

Where they are (2026-12-31): in the ShaderCache objects of the Unreal packages (tools/ue3_package.py), as in Mass
Effect 1; and in two loose files, BioGame/CookedXenon/GlobalShaders-Xbox360.bin (the engine's own and the menus') and
media/effects/SimpleShaders.fxobj. Each package carries the shaders of its own materials, so most are there many times.
Each is a plain Xbox 360 shader container, the very blob CreateVertexShader / CreatePixelShader receive: big-endian,
0x102A1100 (pixel) or 0x102A1101 (vertex), the virtual (header) size at +4 and the microcode size at +8. So the game's
shaders can be converted on the computer from the disc, with no capture run. The program itself (default.xex) has none.

  python3 tools/me2nx_extract_shaders.py [--game assets/game_root] [--dlc folder ...] [--out out/shaders/dump] [--only TEXT]

--only TEXT: only the packages whose path holds TEXT (a small set for a quick test); may be repeated.
Needs the xxhash package (pip install xxhash; the toolchain venv of tools/mac/env.sh has it).
Never commit the output: it is the game's code.
"""
import argparse
import bisect
import os
import re
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ue3_package  # noqa: E402

try:
    import xxhash
except ImportError:
    sys.exit('needs the xxhash package: pip install xxhash (or source tools/mac/env.sh for the toolchain venv)')

SIGNATURE = re.compile(rb'\x10\x2a\x11[\x00\x01]')
_seen = set()  # per worker: the containers it has already sent back


def be32(blob, offset):
    return struct.unpack_from('>I', blob, offset)[0]


def layout_problem(blob):
    """The runtime's checks on a 0x102A11xx container (tools/deko/container_check.h); None if it passes."""
    if len(blob) < 36:
        return 'container too short'
    signature = be32(blob, 0)
    if signature & 0xFFFFFF00 != 0x102A1100:
        return 'not a 0x102A11xx container'
    vertex = signature & 1
    virtual_size, header = be32(blob, 4), be32(blob, 24)
    if be32(blob, 28) or be32(blob, 32):
        return 'words 28 and 32 are not zero (XenosRecomp skips it)'
    if header + 8 > len(blob):
        return 'shader header outside the container'
    start, size = virtual_size + be32(blob, header), be32(blob, header + 4)
    if size == 0 or size % 4 or start + size > len(blob):
        return 'microcode outside the container'
    if header >= virtual_size or header + (40 if vertex else 32) > virtual_size:
        return 'shader header outside the virtual part'
    return None


def loose_files(folder):
    """The files that hold containers one after another, outside any package."""
    for base, folders, files in os.walk(folder):
        folders.sort()
        for name in sorted(files):
            if name.lower().endswith('.fxobj') or name.lower().startswith('globalshaders'):
                yield os.path.join(base, name)


def shaders_of(path):
    """(path, containers found, signatures that are no container, [(digest, container, problem)] new to this worker)."""
    found, stray, new = 0, 0, []
    if path.lower().endswith('.xxx'):
        package = ue3_package.Package(path)
        data = bytes(package.data)
        caches = sorted((e.offset, e.offset + e.size) for e in package.exports
                        if package.object_name(e.class_index) == 'ShaderCache')
    else:
        with open(path, 'rb') as f:
            data = f.read()
        caches = [(0, len(data))]
    starts = [c[0] for c in caches]
    for m in SIGNATURE.finditer(data):
        at = m.start()
        i = bisect.bisect_right(starts, at) - 1
        size = be32(data, at + 4) + be32(data, at + 8) if at + 12 <= len(data) else 0
        if i < 0 or at + size > caches[i][1] or size < 36:
            stray += 1
            continue
        container = data[at:at + size]
        found += 1
        digest = xxhash.xxh3_64_hexdigest(container)
        if digest not in _seen:
            _seen.add(digest)
            new.append((digest, container, layout_problem(container)))
    return path, found, stray, new


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--game', default=os.path.join(ue3_package.ROOT, 'assets', 'game_root'))
    ap.add_argument('--dlc', nargs='*', default=[], help="extracted DLC folders")
    ap.add_argument('--out', default=os.path.join(ue3_package.ROOT, 'out', 'shaders', 'dump'))
    ap.add_argument('--only', action='append', default=[])
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) // 2))
    args = ap.parse_args()
    paths = [p for folder in [args.game] + args.dlc for p in ue3_package.packages_in(folder)]
    paths += [p for folder in [args.game] + args.dlc for p in loose_files(folder)]
    if args.only:
        paths = [p for p in paths if any(t in p for t in args.only)]
    if not paths:
        sys.exit(f'{args.game}: no .xxx packages: pass --game with the extracted disc')
    os.makedirs(args.out, exist_ok=True)
    ue3_package._decoder()  # compiled once, before the workers start
    rows, total, strays, holders = {}, 0, 0, 0
    with ProcessPoolExecutor(args.jobs) as pool:
        for path, found, stray, new in pool.map(shaders_of, paths, chunksize=4):
            total, strays, holders = total + found, strays + stray, holders + bool(found)
            for digest, container, problem in new:
                if digest in rows:
                    continue
                kind = 'vs' if container[3] & 1 else 'ps'
                rows[digest] = (digest, kind, be32(container, 8), problem or 'ok', os.path.relpath(path, args.game))
                with open(os.path.join(args.out, f'{kind}_{digest}.bin'), 'wb') as f:
                    f.write(container)
    with open(os.path.join(args.out, 'index.tsv'), 'w') as f:
        f.write('xxh3\tkind\tmicrocode_bytes\tlayout\tfirst_package\n')
        for row in sorted(rows.values()):
            f.write('\t'.join(str(x) for x in row) + '\n')
    vertex = sum(r[1] == 'vs' for r in rows.values())
    bad = sum(r[3] != 'ok' for r in rows.values())
    print(f'{len(paths)} files, {holders} with shaders: {total} containers, {len(rows)} different ({vertex} vertex, '
          f'{len(rows) - vertex} pixel) to {args.out}; {bad} fail a layout check (see index.tsv); {strays} chance matches '
          f'of the signature left out')


if __name__ == '__main__':
    main()
