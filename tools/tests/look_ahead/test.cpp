// Passes of made-up lists of meshes through me2nx_look_ahead.h: nothing outside the made-up memory is read, whatever is
// missing in it; every line a draw needs was asked for before that draw, unless several meshes before it were left out (the
// last step is made two meshes ahead); meshes left out and drawn twice do no harm.
//   clang++ -std=c++20 -O1 -g -I app/me2nx_src tools/tests/look_ahead/test.cpp && ./a.out
#include <sys/mman.h>

#include <cstdio>
#include <cstdlib>
#include <random>
#include <unordered_map>

static const unsigned char* g_base;
static std::unordered_map<unsigned, unsigned> g_asked;  // line -> at which draw
static unsigned g_draw;
static void Asked(const unsigned char* p) { g_asked[unsigned((p - g_base) >> 6)] = g_draw; }
#define ME2NX_ASK(line) Asked(line)
#include "me2nx_look_ahead.h"
using namespace me2nx::ahead;

static uint8_t* mem;
static std::mt19937 rnd(7);
static uint32_t R(uint32_t n) { return rnd() % n; }
static constexpr uint32_t kHeap = 0x40000000, kBytes = 64 << 20;
static uint32_t top;
// Each thing in a place of its own, in no order; the memory after the heap cannot be read.
static uint32_t New(uint32_t bytes) {
  const uint32_t at = top;
  top += ((bytes + 3) & ~3u) + 4 * R(40);
  if (top > kHeap + kBytes) std::printf("heap full\n"), std::exit(1);
  return at;
}
static void Put(uint32_t va, uint32_t v) { v = __builtin_bswap32(v), std::memcpy(mem + va, &v, 4); }
static uint32_t Resource(uint32_t holder_bytes, bool may_miss) {  // a buffer: +20 -> +8 -> Direct3D's
  if (may_miss && R(20) == 0) return 0;
  const uint32_t b = New(holder_bytes), o = New(12), d = New(32);
  if (!may_miss || R(20)) Put(b + 20, o);
  if (!may_miss || R(20)) Put(o + 8, d);
  return b;
}

struct Drawn {
  uint32_t entry, mesh, link;
  bool first, two_sides, left_out;
};

int main() {
  mem = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
  if (mem == MAP_FAILED || mprotect(mem + kHeap, kBytes, PROT_READ | PROT_WRITE)) return std::printf("no memory\n"), 1;
  g_base = mem;
  unsigned long draws = 0, needed = 0, near_missing = 0, far_missing = 0, material = 0, material_missing = 0, lost = 0, bad = 0;
  LookAhead list;
  for (int scene = 0; scene < 40; ++scene) {
    top = kHeap;
    std::memset(mem + kHeap, 0, kBytes);
    std::vector<Drawn> all;
    std::unordered_map<uint32_t, std::vector<uint32_t>> materials;  // link -> the lines its material reads
    const Kind kind{uint16_t(104 + 4 * R(7)), R(3) == 0};
    for (uint32_t links = R(60), l = 0; l < links; ++l) {
      const uint32_t link = New(140), factory = R(30) ? New(412) : 0, count = R(6);
      Put(link + 12, factory), Put(link + 16, New(88));
      for (uint32_t at : {24u, 28u}) Put(link + at, New(208));
      Put(link + 32, rnd());  // not always a pointer: must not be followed
      if (factory) {
        Put(factory + (kind.places_only ? 408 : 212), R(40) ? count : 0xFFFF);
        for (uint32_t i = 0; i < 16; ++i) Put(factory + (kind.places_only ? 216 : 20) + 12 * i, Resource(24, true));
      }
      if (R(10)) {
        const uint32_t cached = New(8), v = New(12), p = New(12);
        Put(link + kind.bound, cached), Put(link + kind.bound + 4, p), Put(v + 8, New(128)), Put(p + 8, New(128));
        if (R(10)) Put(cached, v);
      }
      for (uint32_t i = R(50); i-- > 0;) materials[link].push_back(New(4));
      for (uint32_t i = 0, n = 1 + R(5); i < n; ++i) {
        const uint32_t entry = New(16), mesh = New(220);
        Put(entry + 4, mesh), Put(mesh, Resource(24, true)), Put(mesh + 216, R(20) ? New(152) : 0);
        all.push_back({entry, mesh, link, i == 0, R(4) == 0, R(8) == 0});
      }
    }
    for (int frame = 0; frame < 40; ++frame) {
      g_asked.clear(), g_draw = 1;
      list.Clear();
      for (const Drawn& d : all) list.Add(d.entry, d.link, kind);
      if (list.size() != all.size()) ++bad;
      list.Start(mem);
      uint32_t set = 0;
      size_t place = 0, since = 0;
      for (const Drawn& d : all) {
        ++g_draw, ++place;
        if (d.left_out) { ++since; continue; }
        const auto need = [&](uint32_t va, unsigned long& of, unsigned long& not_asked) {
          ++of;
          const auto it = g_asked.find(va >> 6);
          if (it == g_asked.end() || it->second >= g_draw) ++not_asked;
        };
        if (set != d.link) {  // the material is set
          set = d.link;
          const bool known = frame > 0 && d.first && since == 0;
          for (uint32_t line : materials[d.link]) {
            if (known) need(line, material, material_missing);
            if (Notes* const notes = list.writing()) notes->Note(line, 4);
          }
        }
        unsigned long& missing = since < 2 ? near_missing : far_missing;
        need(d.entry, needed, missing);
        for (uint32_t at = 0; at < 220; at += 4) need(d.mesh + at, needed, missing);
        if (const uint32_t b = Load(mem, d.mesh)) {
          need(b + 20, needed, missing);
          if (const uint32_t o = Load(mem, b + 20)) {
            need(o + 8, needed, missing);
            if (const uint32_t h = Load(mem, o + 8)) need(h + 24, needed, missing);
          }
        }
        for (int side = 0; side < 1 + d.two_sides; ++side) list.Step(mem, d.mesh);
        if (R(50) == 0) list.Step(mem, kHeap + 4 * R(1000)), list.Step(mem, d.mesh);  // something else is drawn in between
        ++draws, since = 0;
      }
      list.Clear();
      list.Step(mem, kHeap);  // after the pass
      if (list.active()) ++bad;
    }
  }
  lost = list.lost;
  std::printf("%lu draws, %u found, %lu not in the list; reads that were not asked for: %lu of %lu, and %lu after several left out; of materials: %lu of %lu\n",
              draws, list.found, lost, near_missing, needed, far_missing, material_missing, material);
  const bool ok = !bad && list.found >= draws && near_missing == 0 && material_missing * 50 < material;
  std::printf(ok ? "all right\n" : "WRONG\n");
  return !ok;
}
