/* ME1-NX (2026-12-30): FNV-1a 64 for tools/deko3d_variant_cache.py (a DKSH cache record's key is the hash of its GLSL
 * text). In Python the 1.5 GB of Mass Effect's variants took longer than reading them; built by that tool with the
 * computer's own C compiler. h: the state so far (0xcbf29ce484222325 to start). */
#include <stddef.h>
#include <stdint.h>

uint64_t me2nx_fnv1a64(uint64_t h, const unsigned char* data, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    h ^= data[i];
    h *= 0x100000001b3ull;
  }
  return h;
}
