#!/usr/bin/env python3
"""Builds the SD card's DLC store for Mass Effect 2 from your downloaded DLC packages.

  python3 tools/me2nx_dlc_store.py SOURCE [--out out/dlc_sd/switch/me2-nx/me2] [--loose] [--keep-loose] [--verify]

SOURCE is a folder of Xbox 360 content packages (or a disc image with a content/ folder). Mass Effect 2's DLC are STFS
packages (LIVE, content type 00000002, title 454108CE): Zaeed, Normandy Crash Site, Firewalker, Kasumi, Overlord, Lair of
the Shadow Broker, Arrival and Genesis. Packages of other titles or types are skipped.

The console keeps them on the hard drive, where the game finds them with XamContentCreateEnumerator(type 2) and opens
each with XamContentCreateEx. The SDK's ContentManager answers both from the user data root on the SD card
(/switch/me2-nx/me2), so this lays them out there the same way:

  <out>/0000000000000000/454108CE/00000002/<package file name>/<package file name>.nxpack + .nxidx
  <out>/0000000000000000/454108CE/Headers/00000002/<package file name>.header

Each package is unpacked on this computer (tools/stfs_extract.py) into <out>.loose/, then packed into one asset pack
(tools/build_dlc_packs.py, the game pack's format), so the card gets a few files instead of thousands and a mount reads
one index. --loose writes the unpacked folders to <out> instead (the SDK mounts either).

The .header is the SDK's: XCONTENT_AGGREGATE_DATA (0x148 bytes, big-endian: device 1 = HDD, content type 2, the
package's English display name, its file name, xuid 0, the title id) followed by the licence mask (uint32, little-
endian), which XamContentCreateEx hands back to the game: the OR of the bits of every licence the package carries.

The packages hold Unreal packages with shaders of their own: with --keep-loose, tools/me2nx_extract_shaders.py --dlc
<out>.loose adds them to the shader build.

Nothing here is part of the repository: the output is game data and goes to ignored folders only.
"""
import argparse
import os
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_asset_pack as pack  # noqa: E402
import build_dlc_packs  # noqa: E402
import extract_iso  # noqa: E402
import stfs_extract  # noqa: E402

ME2NX_TITLE_ID = 0x454108CE
MARKETPLACE = 0x00000002
HDD_DEVICE = 1
LICENSES_AT = 0x22C   # 16 x (u64 id, u32 bits, u32 flags), big-endian
HEADER_SIZE = 0x148   # sizeof(XCONTENT_AGGREGATE_DATA), sdk/include/rex/system/xam/content_manager.h


def is_package(path):
    try:
        with open(path, 'rb') as f:
            return f.read(4) in (b'LIVE', b'PIRS', b'CON ')
    except OSError:
        return False


def license_mask(path):
    with open(path, 'rb') as f:
        f.seek(LICENSES_AT)
        raw = f.read(16 * 16)
    mask = 0
    for i in range(16):
        lic_id, bits, _flags = struct.unpack_from('>QII', raw, i * 16)
        if lic_id:
            mask |= bits
    return mask


def header_bytes(display_name, file_name, title_id, mask):
    """The SDK's <name>.header: XCONTENT_AGGREGATE_DATA as it lies in memory, then the licence mask."""
    h = bytearray(HEADER_SIZE)
    struct.pack_into('>II', h, 0x000, HDD_DEVICE, MARKETPLACE)
    name = display_name.encode('utf-16-be')[:127 * 2]       # 128 UTF-16 units, NUL-terminated
    h[0x008:0x008 + len(name)] = name
    raw = file_name.encode('ascii')[:42]                     # file_name_raw[42] + padding[2] (left 0)
    h[0x108:0x108 + len(raw)] = raw
    struct.pack_into('>Q', h, 0x138, 0)                      # xuid: common content (be<u64>, 8-aligned)
    struct.pack_into('>I', h, 0x140, title_id)
    return bytes(h) + struct.pack('<I', mask)


def find_packages(folder):
    found = []
    for root, _, names in os.walk(folder):
        for n in sorted(names):
            p = os.path.join(root, n)
            if is_package(p):
                found.append(p)
    return sorted(found)


def packages_from_iso(iso, work):
    """Copies the content/ packages of a disc image into work/ (the rest of the disc is not needed)."""
    with open(iso, 'rb') as fh:
        base, description = extract_iso.find_partition(fh)
        root_sector, root_size = extract_iso.read_volume_descriptor(fh, base)
        print(f'{os.path.basename(iso)}: game partition at 0x{base:08X} ({description})')
        for path, entry in extract_iso.walk(fh, base, root_sector, root_size):
            if entry['is_dir'] or not path.lower().startswith('content/'):
                continue
            dest = extract_iso._safe_destination(work, path)
            if os.path.isfile(dest) and os.path.getsize(dest) == entry['size']:
                continue
            print(f'  copying {path} ({entry["size"] >> 20} MB)')
            extract_iso.extract_file(fh, base, entry, dest)
    return find_packages(work)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source', help='a folder of content packages, or a disc image that holds some')
    ap.add_argument('--out', default='out/dlc_sd/switch/me2-nx/me2',
                    help='the user data root to fill (default: out/dlc_sd/switch/me2-nx/me2, the card\'s layout)')
    ap.add_argument('--loose', action='store_true', help='unpacked folders in OUT instead of asset packs')
    ap.add_argument('--keep-loose', action='store_true', help='keep <out>.loose after packing')
    ap.add_argument('--verify', action='store_true', help='reread every pack and check its data checksum')
    a = ap.parse_args()

    out = os.path.abspath(a.out)
    loose = out if a.loose else out + '.loose'
    if os.path.isfile(a.source):
        packages = packages_from_iso(a.source, out + '.disc')
    else:
        packages = find_packages(a.source)
    if not packages:
        sys.exit(f'no Xbox 360 content packages in {a.source}')

    stored = []
    for i, path in enumerate(packages, 1):
        p = stfs_extract.Stfs(path)
        name = os.path.basename(path)
        if p.content_type != MARKETPLACE:
            print(f'[{i}/{len(packages)}] {name}: content type {p.content_type:08X}, not DLC: skipped')
            continue
        if p.title_id != ME2NX_TITLE_ID:
            print(f'[{i}/{len(packages)}] {name}: title {p.title_id:08X}, not Mass Effect 2: skipped')
            continue
        if len(name) > 42:
            sys.exit(f'{name}: a package file name has at most 42 characters')
        mask = license_mask(path)
        if mask == 0:
            print(f'  warning: {name} carries no licence bits; granting bit 1 as for an unrestricted package')
            mask = 1
        title = f'{p.title_id:08X}'
        folder = os.path.join(loose, '0000000000000000', title, f'{MARKETPLACE:08X}', name)
        header = os.path.join(loose, '0000000000000000', title, 'Headers', f'{MARKETPLACE:08X}', name + '.header')
        print(f'[{i}/{len(packages)}] {p.display_name} ({name}, licence mask {mask:08X})')
        done = os.path.join(folder, '.unpacked')
        if os.path.isfile(done) and os.path.isfile(header):
            print('  already unpacked')
        else:
            shutil.rmtree(folder, ignore_errors=True)
            os.makedirs(folder)
            count, total = stfs_extract.extract(p, folder)
            print(f'  {count} entries, {total / 2**20:.1f} MiB')
            os.makedirs(os.path.dirname(header), exist_ok=True)
            with open(header, 'wb') as f:
                f.write(header_bytes(p.display_name, name, p.title_id, mask))
            open(done, 'wb').close()
        stored.append((title, name, folder, header))

    if a.loose:
        for _, _, folder, _ in stored:
            os.remove(os.path.join(folder, '.unpacked'))
        print(f'done: {len(stored)} packages unpacked in {out}')
        return

    for i, (title, name, folder, header) in enumerate(stored, 1):
        target = os.path.join(out, '0000000000000000', title, f'{MARKETPLACE:08X}', name)
        os.makedirs(target, exist_ok=True)
        print(f'pack [{i}/{len(stored)}] {name}')
        marker = os.path.join(folder, '.unpacked')
        os.remove(marker)                   # not part of the pack
        paths = pack.build(folder, target, name)
        open(marker, 'wb').close()
        if a.verify:
            pack.verify(*paths)
        build_dlc_packs.link_or_copy(
            header, os.path.join(out, '0000000000000000', title, 'Headers', f'{MARKETPLACE:08X}', name + '.header'))
    if not a.keep_loose:
        shutil.rmtree(loose, ignore_errors=True)
    files = sum(len(n) for _, _, n in os.walk(out))
    size = sum(os.path.getsize(os.path.join(r, f)) for r, _, n in os.walk(out) for f in n)
    print(f'done: {len(stored)} packages -> {files} files ({size >> 20} MB) in {out}')


if __name__ == '__main__':
    main()
