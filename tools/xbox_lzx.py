"""Unpacks the Xbox 360's XMemCompress LZX data (the "native" chunked form), in plain Python.

  from xbox_lzx import decompress
  data = decompress(blob, unpacked_size)

The packed data is a list of chunks, each a big-endian header and its bytes: `FF, unpacked size (u16), packed size (u16)`,
or only `packed size (u16)` for a full 32 KB chunk. The chunks' bytes together are one LZX stream (window 128 KB), as in
Microsoft's cabinet format: 16-bit little-endian words read from the high bit down, blocks of three kinds (verbatim,
aligned offset, uncompressed), Huffman trees whose code lengths are sent as differences from the block before.
Written for small files (Dragon Age II's shaders, tools/me2nx_extract_shaders.py): it is slow on megabytes.
Checked against libmspack on all 442 of them; they are at most 6 KB, so the uncompressed block and the realignment after
32 KB have not been met in real data.
"""
import struct

FRAME = 0x8000
EXTRA = [0, 0] + [i // 2 - 1 for i in range(2, 36)] + [17] * 16
BASE = [0]
for _e in EXTRA[:-1]:
    BASE.append(BASE[-1] + (1 << _e))


class LzxError(ValueError):
    pass


class _Bits:
    def __init__(self, data):
        self.data, self.pos, self.acc, self.n = data, 0, 0, 0

    def fill(self, need):
        while self.n < need:
            w = self.data[self.pos:self.pos + 2]
            self.pos += 2
            if self.pos > len(self.data) + 8:
                raise LzxError('the stream ends early')
            self.acc = (self.acc << 16) | (int.from_bytes(w, 'little') if w else 0)
            self.n += 16

    def read(self, count):
        if not count:
            return 0
        self.fill(count)
        self.n -= count
        v = self.acc >> self.n
        self.acc &= (1 << self.n) - 1
        return v

    def symbol(self, tree):
        codes, longest = tree
        self.fill(longest)
        for length in range(1, longest + 1):
            hit = codes.get((length, self.acc >> (self.n - length)))
            if hit is not None:
                self.n -= length
                self.acc &= (1 << self.n) - 1
                return hit
        raise LzxError('invalid Huffman code')


def _tree(lengths):
    codes, code = {}, 0
    longest = max(lengths)
    for length in range(1, longest + 1):
        for symbol, l in enumerate(lengths):
            if l == length:
                codes[(length, code)] = symbol
                code += 1
        code <<= 1
    return codes, longest


def _read_lengths(bits, lengths, first, last):
    pre = _tree([bits.read(4) for _ in range(20)])
    i = first
    while i < last:
        z = bits.symbol(pre)
        if z == 17 or z == 18:
            run = bits.read(4) + 4 if z == 17 else bits.read(5) + 20
            value = 0
        elif z == 19:
            run = bits.read(1) + 4
            value = (lengths[i] - bits.symbol(pre)) % 17
        else:
            run, value = 1, (lengths[i] - z) % 17
        for i in range(i, min(i + run, last)):
            lengths[i] = value
        i += 1


def chunks(blob):
    """The LZX stream: the chunks' bytes joined."""
    out, p = [], 0
    while p + 2 <= len(blob):
        if blob[p] == 0xFF:
            if p + 5 > len(blob):
                break
            size = struct.unpack_from('>H', blob, p + 3)[0]
            p += 5
        else:
            size = struct.unpack_from('>H', blob, p)[0]
            p += 2
        if not size:
            break
        if p + size > len(blob):
            raise LzxError('a chunk runs past the end')
        out.append(blob[p:p + size])
        p += size
    return b''.join(out)


def decompress(blob, size, window_bits=17):
    slots = {15: 30, 16: 32, 17: 34, 18: 36, 19: 38, 20: 42, 21: 50}[window_bits]
    bits, out = _Bits(chunks(blob)), bytearray()
    if bits.read(1):
        raise LzxError('x86 call translation: not used by Xbox 360 data')
    main_len, len_len = [0] * (256 + slots * 8), [0] * 249
    r0 = r1 = r2 = 1
    while len(out) < size:
        kind, left = bits.read(3), bits.read(24)
        if kind == 3:                                     # uncompressed: 16-bit aligned, R0-R2, the bytes
            if bits.n == 0:                               # already aligned: one word of padding is there all the same
                bits.fill(1)
            bits.pos -= 2 * (bits.n // 16)                # whole words read ahead go back
            bits.acc = bits.n = 0
            r0, r1, r2 = struct.unpack_from('<III', bits.data, bits.pos)
            bits.pos += 12
            out += bits.data[bits.pos:bits.pos + left]
            bits.pos += left + (left & 1)
            continue
        if kind not in (1, 2):
            raise LzxError(f'invalid block type {kind}')
        aligned = _tree([bits.read(3) for _ in range(8)]) if kind == 2 else None
        _read_lengths(bits, main_len, 0, 256)
        _read_lengths(bits, main_len, 256, len(main_len))
        main = _tree(main_len)
        _read_lengths(bits, len_len, 0, 249)
        lens = _tree(len_len) if any(len_len) else None
        end = len(out) + left
        while len(out) < min(end, size):
            frame_end = (len(out) // FRAME + 1) * FRAME
            s = bits.symbol(main)
            if s < 256:
                out.append(s)
            else:
                s -= 256
                length = s & 7
                if length == 7:
                    if lens is None:
                        raise LzxError('a length without a length tree')
                    length += bits.symbol(lens)
                length += 2
                slot = s >> 3
                if slot == 0:
                    offset = r0
                elif slot == 1:
                    offset, r1 = r1, r0
                elif slot == 2:
                    offset, r2 = r2, r0
                else:
                    extra = EXTRA[slot]
                    if aligned and extra >= 3:
                        offset = BASE[slot] - 2 + (bits.read(extra - 3) << 3)
                        offset += bits.symbol(aligned)
                    else:
                        offset = BASE[slot] - 2 + bits.read(extra)
                    r2, r1 = r1, r0
                r0 = offset
                if offset > len(out):
                    raise LzxError('a match before the start')
                for _ in range(length):
                    out.append(out[-offset])
            if len(out) >= frame_end and bits.n % 16:     # the stream is 16-bit aligned after every 32 KB
                drop = bits.n % 16
                bits.n -= drop
                bits.acc &= (1 << bits.n) - 1
    if len(out) != size:
        raise LzxError(f'{len(out)} bytes, {size} expected')
    return bytes(out)
