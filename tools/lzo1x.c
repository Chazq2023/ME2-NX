// LZO1X block decoder for Mass Effect's Unreal packages (tools/ue3_package.py), written from the format's public
// description (the Linux kernel's Documentation/staging/lzo.rst). Every read and write is bounds-checked: a damaged block
// gives an error, never a write outside the output.
//
//   int me2nx_lzo1x_decode(const uint8_t *in, size_t in_size, uint8_t *out, size_t out_size)
//     -> bytes written, or -1 (input ran out), -2 (output would overflow), -3 (match before the start), -4 (bad code)
#include <stddef.h>
#include <stdint.h>

#define NEED_IN(n) do { if ((size_t)(end - p) < (size_t)(n)) return -1; } while (0)
#define NEED_OUT(n) do { if (out_size - o < (size_t)(n)) return -2; } while (0)

int me2nx_lzo1x_decode(const uint8_t *p, size_t in_size, uint8_t *out, size_t out_size) {
  const uint8_t *const end = p + in_size;
  size_t o = 0, length, distance, literals;
  unsigned state = 0;  // literals the last instruction copied: 0-3, or 4 for "four or more"

  NEED_IN(1);
  if (*p > 17) {  // the first byte may be a plain literal run
    literals = (size_t)*p++ - 17;
    state = literals < 4 ? (unsigned)literals : 4;
    goto copy_literals;
  }
  for (;;) {
    NEED_IN(1);
    const unsigned c = *p++;
    if (c < 16) {
      if (state == 0) {  // a long literal run
        length = c;
        if (!length) {
          for (;;) {
            NEED_IN(1);
            if (*p) break;
            length += 255;
            ++p;
          }
          length += 15 + *p++;
        }
        literals = length + 3;
        state = 4;
        goto copy_literals;
      }
      NEED_IN(1);
      distance = ((size_t)*p++ << 2) + (c >> 2) + 1;
      length = 2;
      if (state == 4) { distance += 2048; length = 3; }
      state = c & 3;
    } else if (c >= 64) {
      NEED_IN(1);
      distance = ((size_t)*p++ << 3) + ((c >> 2) & 7) + 1;
      length = (c >> 5) + 1;
      state = c & 3;
    } else {
      const unsigned mask = c >= 32 ? 31 : 7;
      length = c & mask;
      if (!length) {
        for (;;) {
          NEED_IN(1);
          if (*p) break;
          length += 255;
          ++p;
        }
        length += mask + *p++;
      }
      length += 2;
      NEED_IN(2);
      const unsigned low = p[0] | (unsigned)p[1] << 8;
      p += 2;
      distance = low >> 2;
      state = low & 3;
      if (c >= 32) {
        distance += 1;
      } else {
        distance += (size_t)(c & 8) << 11;
        if (!distance) return (length == 3 && p == end) ? (int)o : -4;  // the end marker 11 00 00
        distance += 16384;
      }
    }
    if (distance > o) return -3;
    NEED_OUT(length);
    for (const size_t stop = o + length; o < stop; ++o) out[o] = out[o - distance];
    literals = state;
  copy_literals:
    NEED_IN(literals);
    NEED_OUT(literals);
    while (literals) { out[o++] = *p++; --literals; }
  }
}
