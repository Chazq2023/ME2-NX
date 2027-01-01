#!/usr/bin/env python3
"""Merges the two discs of Mass Effect 2 (Xbox 360) into one game folder, assets/game_root.

  python3 tools/me2nx_extract_discs.py "Mass Effect 2 Disc 1.iso" "Mass Effect 2 Disc 2.iso" [-o assets/game_root]
  ... --check     compare only, write nothing

Both discs hold a whole game (program, engine packages, the shared textures) and the levels of their half of the story.
Every file that is on both is compared byte for byte and written once. A file whose content differs is reported, disc 1's
copy goes into the folder and disc 2's into out/disc2_different/ to be looked at. The two programs, default.xex and
Unreap.xex (the importer of Mass Effect's saves), are expected to differ: their headers name the disc. The console's system update ($SystemUpdate) is left out.

A file that is already there with the right size is not written again (--fresh writes all of them).
"""
import argparse
import os
import struct
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import extract_iso  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TITLE_ID = 0x454108CE
MEDIA_IDS = (0x6EE5A52F, 0x027D8AAF)   # the discs this port is built and tested with (README, "Supported editions")
EXPECTED_DIFFERENT = {'default.xex', 'unreap.xex'}   # their headers name the disc
BLOCK = 4 << 20


class Disc:
    def __init__(self, path):
        self.path, self.local = path, threading.local()
        with open(path, 'rb') as fh:
            self.base, _ = extract_iso.find_partition(fh)
            root = extract_iso.read_volume_descriptor(fh, self.base)
            entries = list(extract_iso.walk(fh, self.base, *root))
        self.files = {p.lower(): (p, e) for p, e in entries
                      if not e['is_dir'] and not p.startswith(extract_iso.SKIP)}
        self.title, self.media, self.number, self.count = self._execution_info()

    def handle(self):
        if not hasattr(self.local, 'fh'):
            self.local.fh = open(self.path, 'rb', buffering=0)
        return self.local.fh

    def blocks(self, entry):
        fh, at, left = self.handle(), self.base + entry['sector'] * extract_iso.SECTOR, entry['size']
        while left:
            fh.seek(at)
            data = fh.read(min(BLOCK, left))
            if not data:
                raise extract_iso.ExtractError(f'{self.path}: ends inside {entry["name"]}')
            yield data
            at, left = at + len(data), left - len(data)

    def _execution_info(self):
        head = next(self.blocks(self.files['default.xex'][1]))
        for i in range(struct.unpack_from('>I', head, 0x14)[0]):
            key, value = struct.unpack_from('>II', head, 0x18 + 8 * i)
            if key == 0x00040006:
                media, _version, _base, title = struct.unpack_from('>IIII', head, value)
                return title, media, head[value + 0x12], head[value + 0x13]
        raise extract_iso.ExtractError(f'{self.path}: default.xex has no execution info')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('discs', nargs=2, metavar='ISO')
    ap.add_argument('-o', '--output', default=extract_iso.default_output())
    ap.add_argument('--check', action='store_true', help='compare only, write nothing')
    ap.add_argument('--fresh', action='store_true', help='write files that are already there again')
    ap.add_argument('--any-media', action='store_true', help='go on with discs that are not the tested ones')
    ap.add_argument('--jobs', type=int, default=4)
    args = ap.parse_args()

    discs = sorted((Disc(p) for p in args.discs), key=lambda d: d.number)
    for d, media in zip(discs, MEDIA_IDS):
        print(f'disc {d.number} of {d.count}: title {d.title:08X}, media {d.media:08X}, {len(d.files)} files  ({d.path})')
        if d.title != TITLE_ID:
            sys.exit(f'this is not Mass Effect 2 (title {TITLE_ID:08X})')
        if d.media != media and not args.any_media:
            sys.exit(f'media {d.media:08X} is not the tested {media:08X}; --any-media goes on anyway')
    if [d.number for d in discs] != [1, 2]:
        sys.exit('needs disc 1 and disc 2')
    one, two = discs

    different, lock, done = [], threading.Lock(), [0, 0]
    total = sum(e['size'] for _, e in one.files.values()) + sum(e['size'] for _, e in two.files.values())

    def write(disc, path, entry, folder):
        dest = extract_iso._safe_destination(folder, path)
        if args.check or (not args.fresh and os.path.isfile(dest) and os.path.getsize(dest) == entry['size']):
            return
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest + '.part', 'wb') as out:       # an interrupted run leaves no short file under the real name
            for data in disc.blocks(entry):
                out.write(data)
        os.replace(dest + '.part', dest)

    def work(key):
        a, b = one.files.get(key), two.files.get(key)
        path, entry = a or b
        write(one if a else two, path, entry, args.output)
        if a and b and (a[1]['size'] != b[1]['size'] or any(x != y for x, y in zip(one.blocks(a[1]), two.blocks(b[1])))):
            with lock:
                different.append(path)
            write(two, *b, os.path.join(ROOT, 'out', 'disc2_different'))
        with lock:
            done[0] += sum(f[1]['size'] for f in (a, b) if f)
            done[1] += 1
            if done[1] % 200 == 0:
                print(f'  {done[1]} files, {100 * done[0] // total} %', flush=True)

    keys = sorted(set(one.files) | set(two.files))
    with ThreadPoolExecutor(args.jobs) as pool:
        for _ in pool.map(work, keys):
            pass
    both = set(one.files) & set(two.files)
    size = sum((one.files.get(k) or two.files[k])[1]['size'] for k in keys)
    print(f'{len(keys)} files, {size / 1e9:.2f} GB: {len(both)} on both discs, {len(one.files) - len(both)} only on disc 1, '
          f'{len(two.files) - len(both)} only on disc 2')
    unexpected = [p for p in different if p.lower() not in EXPECTED_DIFFERENT]
    print(f'different on the two discs: {", ".join(sorted(different)) or "none"}')
    if unexpected:
        print(f'NOT EXPECTED: {len(unexpected)} of them; disc 2\'s copies are in out/disc2_different/')
    return 1 if unexpected else 0


if __name__ == '__main__':
    sys.exit(main())
