#!/usr/bin/env python3
"""Prints the XDK static libraries and the import libraries named in an XEX2 header.

The header is not encrypted, so this needs no keys: it tells which XDK build (D3D9, XAPILIB, XAUDIO, ...) the game
was linked against, which decides how close its Direct3D is to the layouts the renderer hooks expect.

Usage: python3 tools/xex_libs.py assets/game_root/default.xex
"""

import struct
import sys

KEY_STATIC_LIBRARIES = 0x000200FF
KEY_IMPORT_LIBRARIES = 0x000103FF
KEY_EXECUTION_INFO = 0x00040006


def read_headers(data):
    if data[:4] != b"XEX2":
        raise SystemExit("not an XEX2 file")
    count = struct.unpack_from(">I", data, 0x14)[0]
    headers = {}
    for i in range(count):
        key, value = struct.unpack_from(">II", data, 0x18 + i * 8)
        headers[key] = value
    return headers


def static_libraries(data, offset):
    size = struct.unpack_from(">I", data, offset)[0]
    out = []
    pos = offset + 4
    while pos + 16 <= offset + size:
        name = data[pos:pos + 8].rstrip(b"\0").decode("ascii", "replace")
        major, minor, build, qfe_flags = struct.unpack_from(">HHHH", data, pos + 8)
        out.append((name, f"{major}.{minor}.{build}.{qfe_flags & 0xFF}"))
        pos += 16
    return out


def import_libraries(data, offset):
    # { size, string table size, string count, strings[] } then libraries until `size` is used up. Each library:
    # size, SHA-1 digest (20), id, version, min version, name index (u16), record count (u16), records.
    size, string_size, _string_count = struct.unpack_from(">III", data, offset)
    strings = data[offset + 12:offset + 12 + string_size].split(b"\0")
    names = [s.decode("ascii", "replace") for s in strings if s]
    out = []
    pos = offset + 12 + string_size
    while pos < offset + size:
        lib_size = struct.unpack_from(">I", data, pos)[0]
        if lib_size == 0:
            break
        version, version_min = struct.unpack_from(">II", data, pos + 0x1C)
        name_index, record_count = struct.unpack_from(">HH", data, pos + 0x24)

        def fmt(v):
            return f"{v >> 28}.{(v >> 24) & 0xF}.{(v >> 8) & 0xFFFF}.{v & 0xFF}"

        name = names[name_index] if name_index < len(names) else f"#{name_index}"
        out.append((name, fmt(version), fmt(version_min), record_count))
        pos += lib_size
    return out


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    data = open(sys.argv[1], "rb").read(1 << 20)
    headers = read_headers(data)
    if KEY_STATIC_LIBRARIES in headers:
        print("== XDK static libraries ==")
        for name, version in static_libraries(data, headers[KEY_STATIC_LIBRARIES]):
            print(f"  {name:<10} {version}")
    if KEY_IMPORT_LIBRARIES in headers:
        print("== Import libraries ==")
        for name, version, version_min, records in import_libraries(data, headers[KEY_IMPORT_LIBRARIES]):
            print(f"  {name:<14} {version} (min {version_min}), {records} imports")


if __name__ == "__main__":
    main()
