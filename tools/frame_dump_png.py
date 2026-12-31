#!/usr/bin/env python3
"""ME1-NX: the images of me2nx_diag_frame_dump (frame_dump/*.raw next to the NRO) as PNGs, to look at.

  python3 tools/frame_dump_png.py <folder with the .raw files> [--gain N]

Names: f<frame>_<number>_<surface>_<width>x<height>_fmt<plume format>.raw. Values are multiplied by --gain (default 1),
clamped to 0..1 and, except in 8-bit targets, shown with a square root (gamma 2). Prints each image's range and mean.
The images show the game: they belong in out/ (ignored), never in a commit.
"""
import argparse
import array
import math
import pathlib
import re
import struct
import sys
import zlib
from concurrent.futures import ProcessPoolExecutor

half = [struct.unpack("<e", struct.pack("<H", i))[0] for i in range(65536)]
snorm = [max((i - 65536 if i > 32767 else i) / 32767.0, -1.0) for i in range(65536)]
unorm = [i / 65535.0 for i in range(65536)]
byte = [i / 255.0 for i in range(256)]
# plume::RenderFormat -> array type, channels, value of each code
FORMATS = {10: ("H", 4, half), 11: ("H", 4, unorm), 13: ("H", 4, snorm), 20: ("B", 4, byte), 26: ("H", 2, half),
           27: ("H", 2, unorm), 29: ("H", 2, snorm)}


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw, 3)) + chunk(b"IEND", b""))


def convert(job):
    path, gain = job
    m = re.match(r".*_(\d+)x(\d+)_fmt(\d+)$", path.stem)
    if not m or int(m[3]) not in FORMATS:
        return f"{path.name}: a name or format not known here"
    w, h = int(m[1]), int(m[2])
    kind, channels, values = FORMATS[int(m[3])]
    data = array.array(kind, path.read_bytes())
    if len(data) != w * h * channels:
        return f"{path.name}: {len(data)} values, not {w * h * channels}"

    def shown(v):
        if math.isnan(v):
            return 0
        v = min(max(abs(v) * gain if channels == 2 else v * gain, 0.0), 1.0)
        return int((v if kind == "B" else math.sqrt(v)) * 255 + 0.5)

    table = bytes(shown(v) for v in values) if kind == "B" else [shown(v) for v in values]
    rgb = bytearray(w * h * 3)
    stats = []
    for c in range(channels):
        plane = data[c::channels]
        codes = set(plane)
        real = [values[x] for x in codes if math.isfinite(values[x])] or [0.0]
        total = sum(values[x] for x in plane[::7] if math.isfinite(values[x]))
        stats.append((min(real), max(real), total / max(1, len(plane[::7])), len(real) < len(codes)))
        if c < 3:
            rgb[c::3] = bytes(table[x] for x in plane)
    write_png(path.with_suffix(".png"), w, h, bytes(rgb))
    show = lambda k: " ".join(f"{s[k]:.3g}" for s in stats)
    return (f"{path.name}: min {show(0)} | max {show(1)} | mean {show(2)}" +
            (" | has NaN or infinity" if any(s[3] for s in stats) else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", type=pathlib.Path)
    ap.add_argument("--gain", type=float, default=1.0)
    args = ap.parse_args()
    jobs = [(p, args.gain) for p in sorted(args.folder.glob("*.raw"))]
    with ProcessPoolExecutor(6) as pool:
        for line in pool.map(convert, jobs):
            print(line)
    return 0 if jobs else "no .raw files there"


if __name__ == "__main__":
    sys.exit(main())
