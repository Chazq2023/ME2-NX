// The set of the depth pass's cut-out draws (app/src/renut_engine/gpu/render/masked_depth.h):
//   clang++ -std=c++20 -I app/src tools/tests/masked_depth/test.cpp -o /tmp/t && /tmp/t
#include <cstdio>
#include <random>
#include <set>

#include "renut_engine/gpu/render/masked_depth.h"

using namespace renut::gpu;

static int g_failed = 0;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAILED line %d: %s\n", __LINE__, #x); \
      ++g_failed; \
    } \
  } while (0)

struct Matrix {
  uint8_t b[4][16];
  const uint8_t *rows[4];
  Matrix() { for (int i = 0; i < 4; ++i) rows[i] = b[i]; }
  Matrix(const Matrix &) = delete;
};
static void Set(Matrix &m, int r, int c, float f) {
  uint32_t v = __builtin_bswap32(std::bit_cast<uint32_t>(f));
  std::memcpy(m.b[r] + c * 4, &v, 4);
}
static void Place(Matrix &m, float x, float y, float z, float scale = 1.0f) {
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      Set(m, r, c, r == c ? (r < 3 ? scale : 1.0f) : 0.0f);
  Set(m, 3, 0, x), Set(m, 3, 1, y), Set(m, 3, 2, z);
}

int main() {
  // The matrix: an object's placement only.
  Matrix a, b;
  Place(a, 1, 2, 3), Place(b, 1, 2, 3);
  CHECK(MaskedDepthMatrix(a.rows) && MaskedDepthMatrix(a.rows) == MaskedDepthMatrix(b.rows));
  Place(b, 1, 2, 3.0001f);
  CHECK(MaskedDepthMatrix(a.rows) != MaskedDepthMatrix(b.rows));
  Place(b, 1, 2, 3), Set(b, 2, 3, 1.0f);  // a projection
  CHECK(MaskedDepthMatrix(b.rows) == 0);
  Place(b, 1, 2, 3), Set(b, 3, 3, 0.5f);
  CHECK(MaskedDepthMatrix(b.rows) == 0);
  Place(b, 1, 2, 3), Set(b, 0, 3, -0.0f);
  CHECK(MaskedDepthMatrix(b.rows) != 0);

  // The signature: every part counts.
  MaskedDepthDraw d;
  d.matrix = MaskedDepthMatrix(a.rows), d.indices = 0x1000, d.start_index = 6, d.count = 300, d.primitive = 4;
  d.vertices[0] = 0x2003, d.vertices[1] = 0x400, d.target = 0x7000, d.clears = 5;
  const uint64_t s = MaskedDepthSignature(d);
  CHECK(s != 0);
  std::set<uint64_t> all{s};
  const auto differs = [&](auto change) {
    MaskedDepthDraw e = d;
    change(e);
    CHECK(all.insert(MaskedDepthSignature(e)).second);
  };
  differs([](auto &e) { e.matrix ^= 2; });
  differs([](auto &e) { e.indices += 2; });
  differs([](auto &e) { e.start_index = 0; });
  differs([](auto &e) { e.count = 303; });
  differs([](auto &e) { e.primitive = 6; });
  differs([](auto &e) { e.base_vertex = 1; });
  differs([](auto &e) { e.base_vertex = -1; });
  differs([](auto &e) { e.vertices[0] = 0x2007; });
  differs([](auto &e) { e.vertices[1] = 0x404; });
  differs([](auto &e) { e.target += 0x100; });
  differs([](auto &e) { ++e.clears; });
  MaskedDepthDraw none = d;
  none.matrix = 0;
  CHECK(MaskedDepthSignature(none) == 0);

  // The set against std::set, over frames, also when full.
  std::mt19937_64 rng(1);
  static MaskedDepthSet set;
  CHECK(set.Empty() && !set.Has(s));
  for (int frame = 1; frame <= 50; ++frame) {
    set.Frame(uint64_t(frame));
    CHECK(set.Empty());
    std::set<uint64_t> want;
    const int n = frame % 10 == 0 ? 3000 : 200;
    for (int i = 0; i < n; ++i) {
      const uint64_t v = i % 7 == 0 && !want.empty() ? *want.begin() : (rng() | 1) & (i % 3 ? ~0ull : 0xFFFFFFull);
      const bool room = want.size() < MaskedDepthSet::kMost;
      set.Add(v);
      if (room)
        want.insert(v);
      set.Frame(uint64_t(frame));  // the same frame keeps it
    }
    set.Add(0);
    CHECK(set.Count() == want.size());
    for (uint64_t v : want)
      CHECK(set.Has(v));
    for (int i = 0; i < 2000; ++i) {
      const uint64_t v = rng() | 1;
      CHECK(set.Has(v) == (want.count(v) != 0));
    }
    CHECK(!set.Has(0));
  }
  std::printf(g_failed ? "%d checks failed\n" : "masked_depth: ok\n", g_failed);
  return g_failed != 0;
}
