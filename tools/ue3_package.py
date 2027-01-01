"""Reads Mass Effect 2's Unreal Engine 3 packages (.xxx, Xbox 360: file version 512, BioWare's 130) on the computer.
Mass Effect 1's (391 / 92) too: the differences are the depends table's offset in the header, a third number in a
generation, 4 instead of 8 bytes of flags after a name and the package flags at the end of an export.

  from ue3_package import Package
  package = Package(path)          # unpacks the whole file
  package.names, package.imports, package.exports; package.data (bytes, at the offsets the tables use)

  python3 tools/ue3_package.py <file.xxx> [--exports]      what is in one package
  python3 tools/ue3_package.py --check [folder]            unpacks every package and parses its tables

The format, all big-endian: the magic 9E2A83C1, versions, header size, folder name, flags, then count and offset of the
names, exports and imports, the GUID, the generations, the engine's and the cooker's version, the compression kind (2:
LZO1X, tools/lzo1x.c) and a list of chunks {unpacked offset, unpacked size, file offset, packed size}. Offsets in the
tables are offsets into the unpacked file. A chunk is the magic, the block size (the magic again: 0x20000), the packed and
unpacked size, one {packed, unpacked} pair per block, then the blocks.
"""
import argparse
import ctypes
import os
import shutil
import struct
import subprocess
import sys
from collections import Counter, namedtuple

MAGIC, BLOCK = 0x9E2A83C1, 0x20000
Import = namedtuple('Import', 'class_package class_name outer name')
Export = namedtuple('Export', 'class_index super_index outer name archetype flags size offset')
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_lzo = None


def _decoder():
    """tools/lzo1x.c, compiled once into out/tools."""
    global _lzo
    if _lzo is None:
        source = os.path.join(ROOT, 'tools', 'lzo1x.c')
        lib = os.path.join(ROOT, 'out', 'tools', 'liblzo1x' + ('.dylib' if sys.platform == 'darwin' else '.so'))
        if not os.path.exists(lib) or os.path.getmtime(lib) < os.path.getmtime(source):
            cc = shutil.which('clang') or shutil.which('cc') or shutil.which('gcc')
            if not cc:
                sys.exit('needs a C compiler (clang) for tools/lzo1x.c')
            os.makedirs(os.path.dirname(lib), exist_ok=True)
            made = f'{lib}.{os.getpid()}'
            subprocess.run([cc, '-O2', '-shared', '-fPIC', '-o', made, source], check=True)
            os.replace(made, lib)
        _lzo = ctypes.CDLL(lib).me2nx_lzo1x_decode
        _lzo.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
        _lzo.restype = ctypes.c_int
    return _lzo


class PackageError(ValueError):
    pass


class _Reader:
    def __init__(self, data, at=0):
        self.data, self.at = data, at

    def u32(self):
        v, = struct.unpack_from('>I', self.data, self.at)
        self.at += 4
        return v

    def i32(self):
        v, = struct.unpack_from('>i', self.data, self.at)
        self.at += 4
        return v

    def string(self):
        n = self.i32()
        if n < 0:  # UTF-16
            raw = bytes(self.data[self.at:self.at - 2 * n])
            self.at -= 2 * n
            return raw.decode('utf-16-be').rstrip('\0')
        raw = bytes(self.data[self.at:self.at + n])
        self.at += n
        return raw.decode('latin-1').rstrip('\0')


def unpack_chunk(raw, at, packed_size, unpacked_size, out, out_at):
    magic, block, packed, unpacked = struct.unpack_from('>4I', raw, at)
    block = BLOCK if block == MAGIC else block
    if magic != MAGIC or unpacked != unpacked_size:
        raise PackageError(f'chunk at {at:#x}: header {magic:08X}, {unpacked} bytes, expected {unpacked_size}')
    count = (unpacked + block - 1) // block
    sizes = struct.unpack_from(f'>{2 * count}I', raw, at + 16)
    if 16 + 8 * count + packed != packed_size or sum(sizes[0::2]) != packed or sum(sizes[1::2]) != unpacked:
        raise PackageError(f'chunk at {at:#x}: the block sizes do not add up')
    p, decode = at + 16 + 8 * count, _decoder()
    base = ctypes.addressof((ctypes.c_char * len(out)).from_buffer(out))
    for stored, size in zip(sizes[0::2], sizes[1::2]):
        got = decode(raw[p:p + stored], stored, base + out_at, size)
        if got != size:
            raise PackageError(f'block at {p:#x}: {got}, expected {size} bytes')
        p += stored
        out_at += size


class Package:
    def __init__(self, path, tables=True):
        with open(path, 'rb') as f:
            raw = f.read()
        r = _Reader(raw)
        magic, version = r.u32(), r.u32()
        if magic != MAGIC:
            raise PackageError(f'{path}: not an Unreal package ({magic:08X})')
        self.path, self.version, self.licensee = path, version & 0xFFFF, version >> 16
        self.header_size, self.folder, self.flags = r.u32(), r.string(), r.u32()
        (self.name_count, self.name_offset, self.export_count, self.export_offset, self.import_count,
         self.import_offset) = (r.u32() for _ in range(6))
        self.later = self.version >= 512  # Mass Effect 2
        self.depends_offset = r.u32() if self.later else 0
        self.guid = raw[r.at:r.at + 16]
        r.at += 16
        self.generations = [tuple(r.u32() for _ in range(3 if self.later else 2)) for _ in range(r.u32())]
        self.engine, self.cooker = r.u32(), r.u32()
        self._find_chunks(raw, r)
        if self.chunks:
            size = max(c[0] + c[1] for c in self.chunks)
            first = min(c[0] for c in self.chunks)
            out = bytearray(size)
            out[:first] = raw[:first]
            for u_at, u_size, c_at, c_size in self.chunks:
                unpack_chunk(raw, c_at, c_size, u_size, out, u_at)
            self.data = out
        else:
            self.data = raw
        if tables:
            self._tables()

    def _find_chunks(self, raw, r):
        """The words between the versions and the chunk list differ in number: the list is the one that starts at the
        name table (or the header's end) and whose chunks follow each other."""
        for at in range(r.at, min(r.at + 128, len(raw) - 24), 4):
            kind, count, first = struct.unpack_from('>3I', raw, at)
            if kind in (1, 2, 4) and 0 < count < 4096 and first == self.name_offset:
                chunks = [struct.unpack_from('>4I', raw, at + 8 + 16 * i) for i in range(count)]
                if all(a[0] + a[1] == b[0] for a, b in zip(chunks, chunks[1:])):
                    if kind != 2:
                        raise PackageError(f'{self.path}: compression kind {kind} is not handled')
                    self.compression, self.chunks, self.chunk_list = kind, chunks, at
                    return
        self.compression, self.chunks, self.chunk_list = 0, [], None

    def _tables(self):
        r = _Reader(self.data, self.name_offset)
        self.names = []
        for _ in range(self.name_count):
            self.names.append(r.string())
            r.at += 4 if self.later else 8  # flags
        self.names_end = r.at
        r.at = self.import_offset
        self.imports = []
        for _ in range(self.import_count):
            package, kind = self._name(r), self._name(r)
            outer = r.i32()
            self.imports.append(Import(package, kind, outer, self._name(r)))
        self.imports_end = r.at
        r.at = self.export_offset
        self.exports = []
        for _ in range(self.export_count):
            self.exports.append(self._export(r))
        self.exports_end = r.at

    def _name(self, r):
        index, number = r.i32(), r.i32()
        if not 0 <= index < len(self.names):
            raise PackageError(f'{self.path}: name {index} at {r.at - 8:#x} is outside the table')
        return self.names[index] + (f'_{number - 1}' if number > 0 else '')

    def _export(self, r):
        class_index, super_index, outer, name, archetype = r.i32(), r.i32(), r.i32(), self._name(r), r.i32()
        flags = r.u32() << 32 | r.u32()
        size, offset = r.u32(), r.u32()
        components = r.u32()        # {name, export} each
        r.at += 12 * components + 4  # and the export flags
        generations = r.u32()
        r.at += 4 * generations + 16 + (4 if self.later else 0)  # and the GUID, then the package flags
        return Export(class_index, super_index, outer, name, archetype, flags, size, offset)

    def object_name(self, index):
        if index == 0:
            return 'Class'
        return self.exports[index - 1].name if index > 0 else self.imports[-index - 1].name

    def full_name(self, index):
        parts = []
        while index:
            entry = self.exports[index - 1] if index > 0 else self.imports[-index - 1]
            parts.append(entry.name)
            index = entry.outer
        return '.'.join(reversed(parts))

    def body(self, export):
        return self.data[export.offset:export.offset + export.size]


def packages_in(folder):
    for base, folders, files in os.walk(folder):
        folders.sort()
        for name in sorted(files):
            if name.lower().endswith('.xxx') and not name.startswith('._'):
                yield os.path.join(base, name)


def _check(path):
    try:
        p = Package(path)
        ends = max((e.offset + e.size for e in p.exports), default=0)
        problem = ''
        if ends > len(p.data):
            problem = f'an export ends at {ends:#x}, the file at {len(p.data):#x}'
        elif p.exports_end > p.header_size:
            problem = f'the exports end at {p.exports_end:#x}, the header at {p.header_size:#x}'
        return path, problem, len(p.data), Counter(p.object_name(e.class_index) for e in p.exports)
    except (PackageError, struct.error, UnicodeDecodeError, IndexError) as e:
        return path, f'{type(e).__name__}: {e}', 0, Counter()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('path', nargs='?', default=os.path.join(ROOT, 'assets', 'game_root'))
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--exports', action='store_true')
    args = ap.parse_args()
    if args.check:
        from concurrent.futures import ProcessPoolExecutor
        _decoder()
        total, bad, kinds, count = 0, 0, Counter(), 0
        with ProcessPoolExecutor(max(1, (os.cpu_count() or 2) // 2)) as pool:
            for path, problem, size, classes in pool.map(_check, packages_in(args.path), chunksize=8):
                count += 1
                total += size
                kinds += classes
                if problem:
                    bad += 1
                    if bad <= 20:
                        print(f'{os.path.relpath(path, args.path)}: {problem}')
        print(f'{count} packages, {total / 2**30:.1f} GB unpacked, {bad} with a problem')
        print('classes:', ', '.join(f'{k} {v}' for k, v in kinds.most_common(40)))
        print('shader classes:', {k: v for k, v in kinds.items() if 'hader' in k})
        sys.exit(1 if bad else 0)
    p = Package(args.path)
    print(f'{args.path}: version {p.version}/{p.licensee}, flags {p.flags:08X}, {len(p.names)} names, '
          f'{len(p.imports)} imports, {len(p.exports)} exports, {len(p.chunks)} chunks, {len(p.data)} bytes unpacked')
    print(', '.join(f'{k} {v}' for k, v in Counter(p.object_name(e.class_index) for e in p.exports).most_common(30)))
    if args.exports:
        for i, e in enumerate(p.exports, 1):
            print(f'{e.offset:#10x} {e.size:9} {p.object_name(e.class_index):28} {p.full_name(i)}')


if __name__ == '__main__':
    main()
