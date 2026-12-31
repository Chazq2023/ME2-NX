/* ME1-NX (2026-12-30): every compiled shader variant in one compressed file, which the console reads into memory whole
 * before the game starts (app/src/renut_engine/gpu/banjo_renut_deko3d.cpp, LoadShaderPack).
 *
 *   deko3d_pack_cache <DKSH cache (BDKC)> <pack to write> [threads]
 *
 * Mass Effect has 137,929 variants (394 MB). Read one at a time from the SD card when first drawn, each took 3 ms (up
 * to 47 ms) in play, 30 s of reading for one level load. Each is compressed by itself against a dictionary trained on
 * a sample of them (about 4:1), and equal ones are stored once, so any of them is unpacked alone in some microseconds.
 *
 * ME2-NX (2026-12-31), version 2: a variant's size is counted in units of 256 bytes, which every DKSH is a multiple of:
 * 955 of Mass Effect 2's 164,457 variants have 64 KB and more (up to 126), too many for 16 bits of bytes.
 *
 * The file (little-endian): "BDKZ", u32 version 2, the cache's 16-byte compiler tag, u32 count, u32 dictionary bytes,
 * u64 data bytes, u32 data offset, u32 the largest variant; the dictionary; at the next multiple of 16 the entries by
 * ascending key (u64 key, u32 offset in the data, u16 compressed bytes, u16 bytes / 256); at the data offset the zstd frames.
 * Every variant is unpacked again and compared before the file is written.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zdict.h>
#include <zstd.h>

enum { kDictBytes = 256 << 10, kLevel = 19, kUnit = 256, kLargest = 1 << 20 };
#define DKSH_MAGIC 0x48534B44u

typedef struct { uint64_t key; uint32_t offset; uint16_t packed, units; } Entry;
typedef struct { uint64_t key, hash; const uint8_t *data; uint32_t size, blob; } Record;
typedef struct { const uint8_t *data; uint32_t size, packed; uint8_t *out; uint64_t offset; } Blob;

static Record *g_rec;
static Blob *g_blob;
static uint32_t g_blobs, g_threads = 8;
static void *g_dict;
static size_t g_dict_size;
static int g_failed;

static uint64_t fnv1a64(const uint8_t *p, size_t n) {
  uint64_t h = 0xcbf29ce484222325ull;
  while (n--) { h ^= *p++; h *= 0x100000001b3ull; }
  return h;
}
static int by_key(const void *a, const void *b) {
  const Record *x = a, *y = b;
  return x->key < y->key ? -1 : x->key > y->key;
}
static int by_data(const void *a, const void *b) {
  const Record *x = *(Record *const *)a, *y = *(Record *const *)b;
  if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
  if (x->size != y->size) return x->size < y->size ? -1 : 1;
  const int c = memcmp(x->data, y->data, x->size);
  return c ? c : (x->key < y->key ? -1 : x->key > y->key);
}

static void *pack(void *arg) {
  ZSTD_CCtx *c = ZSTD_createCCtx();
  ZSTD_DCtx *d = ZSTD_createDCtx();
  ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, kLevel);
  ZSTD_CCtx_setParameter(c, ZSTD_c_contentSizeFlag, 0);
  ZSTD_CCtx_setParameter(c, ZSTD_c_dictIDFlag, 0);
  ZSTD_CCtx_loadDictionary(c, g_dict, g_dict_size);
  ZSTD_DCtx_loadDictionary(d, g_dict, g_dict_size);
  const size_t room = ZSTD_compressBound(kLargest);
  uint8_t *out = malloc(room), *back = malloc(kLargest);
  for (uint32_t i = (uint32_t)(uintptr_t)arg; i < g_blobs; i += g_threads) {
    Blob *b = &g_blob[i];
    const size_t n = ZSTD_compress2(c, out, room, b->data, b->size);
    if (ZSTD_isError(n) || n > 0xFFFF || ZSTD_decompressDCtx(d, back, kLargest, out, n) != b->size ||
        memcmp(back, b->data, b->size) != 0) {
      __atomic_store_n(&g_failed, 1, __ATOMIC_RELAXED);
      break;
    }
    b->packed = (uint32_t)n;
    b->out = malloc(n);
    memcpy(b->out, out, n);
  }
  free(out);
  free(back);
  ZSTD_freeCCtx(c);
  ZSTD_freeDCtx(d);
  return NULL;
}

static int fail(const char *what) { fprintf(stderr, "deko3d_pack_cache: %s\n", what); return 1; }

int main(int argc, char **argv) {
  if (argc < 3) return fail("usage: deko3d_pack_cache <cache> <pack> [threads]");
  if (argc > 3) g_threads = (uint32_t)atoi(argv[3]);
  if (g_threads < 1 || g_threads > 32) g_threads = 8;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return fail("the cache cannot be read");
  fseek(f, 0, SEEK_END);
  const size_t length = (size_t)ftell(f);
  rewind(f);
  uint8_t *in = malloc(length);
  if (!in || fread(in, 1, length, f) != length) return fail("the cache cannot be read");
  fclose(f);
  if (length < 24 || memcmp(in, "BDKC", 4) != 0) return fail("not a DKSH cache");

  uint32_t count = 0, largest = 0, room = 1024;
  g_rec = malloc(room * sizeof(Record));
  size_t at = 24;
  while (at + 16 <= length) {
    Record r = {0};
    uint32_t magic;
    memcpy(&r.key, in + at, 8);
    memcpy(&r.size, in + at + 8, 4);
    memcpy(&magic, in + at + 12, 4);
    if (r.size < 64 || r.size > kLargest || r.size % kUnit || at + 12 + r.size > length || magic != DKSH_MAGIC) break;
    r.data = in + at + 12;
    if (count == room) g_rec = realloc(g_rec, (room *= 2) * sizeof(Record));
    if (r.size > largest) largest = r.size;
    g_rec[count++] = r;
    at += 12 + r.size;
  }
  if (at != length || !count) return fail("a record that cannot be packed (unfinished, over 1 MB, or no multiple of 256 bytes)");
  for (uint32_t i = 0; i < count; ++i) g_rec[i].hash = fnv1a64(g_rec[i].data, g_rec[i].size);
  qsort(g_rec, count, sizeof(Record), by_key);
  for (uint32_t i = 1; i < count; ++i)
    if (g_rec[i].key == g_rec[i - 1].key) return fail("a key twice");

  Record **order = malloc(count * sizeof(*order));
  for (uint32_t i = 0; i < count; ++i) order[i] = &g_rec[i];
  qsort(order, count, sizeof(*order), by_data);
  g_blob = calloc(count, sizeof(Blob));
  uint64_t unique_bytes = 0;
  for (uint32_t i = 0; i < count; ++i) {
    if (i && order[i]->hash == order[i - 1]->hash && order[i]->size == order[i - 1]->size &&
        memcmp(order[i]->data, order[i - 1]->data, order[i]->size) == 0) {
      order[i]->blob = order[i - 1]->blob;
      continue;
    }
    g_blob[g_blobs].data = order[i]->data;
    g_blob[g_blobs].size = order[i]->size;
    unique_bytes += order[i]->size;
    order[i]->blob = g_blobs++;
  }

  // The dictionary, from variants spread evenly over all of them (100 times its size, as zstd recommends).
  const size_t cap = (size_t)kDictBytes * 100;
  const uint32_t step = (uint32_t)(unique_bytes / cap) + 1;
  uint8_t *samples = malloc(cap + kLargest);
  size_t *sizes = malloc(g_blobs * sizeof(size_t)), total = 0;
  unsigned n = 0;
  for (uint32_t i = 0; i < g_blobs && total < cap; i += step) {
    memcpy(samples + total, g_blob[i].data, g_blob[i].size);
    total += sizes[n++] = g_blob[i].size;
  }
  g_dict = malloc(kDictBytes);
  g_dict_size = ZDICT_trainFromBuffer(g_dict, kDictBytes, samples, sizes, n);
  if (ZDICT_isError(g_dict_size)) return fail(ZDICT_getErrorName(g_dict_size));

  pthread_t threads[32];
  for (uint32_t t = 0; t < g_threads; ++t) pthread_create(&threads[t], NULL, pack, (void *)(uintptr_t)t);
  for (uint32_t t = 0; t < g_threads; ++t) pthread_join(threads[t], NULL);
  if (g_failed) return fail("a variant did not come back as it went in, or takes 64 KB compressed");

  uint64_t data = 0;
  for (uint32_t i = 0; i < g_blobs; ++i) { g_blob[i].offset = data; data += g_blob[i].packed; }
  if (data > 0xFFFFFFFFull) return fail("more than 4 GB");
  const uint32_t entries_at = (48 + (uint32_t)g_dict_size + 15) & ~15u;
  const uint32_t data_at = (entries_at + count * (uint32_t)sizeof(Entry) + 63) & ~63u;
  uint8_t *head = calloc(1, data_at);
  const uint32_t version = 2, dict = (uint32_t)g_dict_size;
  memcpy(head, "BDKZ", 4);
  memcpy(head + 4, &version, 4);
  memcpy(head + 8, in + 8, 16);
  memcpy(head + 24, &count, 4);
  memcpy(head + 28, &dict, 4);
  memcpy(head + 32, &data, 8);
  memcpy(head + 40, &data_at, 4);
  memcpy(head + 44, &largest, 4);
  memcpy(head + 48, g_dict, g_dict_size);
  for (uint32_t i = 0; i < count; ++i) {
    const Blob *b = &g_blob[g_rec[i].blob];
    const Entry e = {g_rec[i].key, (uint32_t)b->offset, (uint16_t)b->packed, (uint16_t)(b->size / kUnit)};
    memcpy(head + entries_at + i * sizeof(Entry), &e, sizeof(e));
  }
  f = fopen(argv[2], "wb");
  int ok = f && fwrite(head, 1, data_at, f) == data_at;
  for (uint32_t i = 0; ok && i < g_blobs; ++i) ok = fwrite(g_blob[i].out, 1, g_blob[i].packed, f) == g_blob[i].packed;
  if (f && fclose(f) != 0) ok = 0;
  if (!ok) { remove(argv[2]); return fail("the pack could not be written"); }
  printf("%u variants (%u different), %.1f MB -> %.1f MB\n", count, g_blobs, (double)length / 1e6,
         (double)(data_at + data) / 1e6);
  return 0;
}
