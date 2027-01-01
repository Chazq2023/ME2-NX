// The other half of material.py: a material with everything random, set by the game's function on one memory and by the
// native one on the other; then the device and the textures have to be the same, bit by bit.
#include <sys/mman.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>

#include "../../../app/me2nx_src/me2nx_material.h"

struct PPCContext;
extern "C" PPCContext* ref_new();
extern "C" void ref_set(PPCContext*, const uint64_t*, const double*);
extern "C" void ref_run(uint32_t, PPCContext*, uint8_t*);
extern "C" volatile unsigned long long g_rex_ro_checked;
volatile unsigned long long g_rex_ro_checked = 0;
extern "C" void RexRoMismatch(unsigned address) noexcept { std::printf("the constant at %08X is another\n", address), std::exit(1); }
extern "C" {
unsigned char g_rex_indirect_census = 0;
void RexIndirectCensus(unsigned, unsigned, unsigned) noexcept {}
}
namespace rex {
unsigned long RegisterLogCategory(const char*) { return 0; }
struct LogCategoryId { unsigned value; };
void* GetLoggerRaw(LogCategoryId) { return nullptr; }
namespace syscount {
void Census(unsigned, unsigned long long) {}
unsigned long CensusSite(unsigned) { return 0; }
}  // namespace syscount
}  // namespace rex

using namespace me2nx::material;
using Clock = std::chrono::steady_clock;

namespace {
constexpr uint32_t kDev = 0x40000000, kHeap = 0x40010000, kBytes = 0x20000, kStack = 0x70010000, kCalls = 0x50000000;
uint8_t *A, *B;
PPCContext* ctx;
std::mt19937 rnd;
double theirs = 0, mine = 0;
uint32_t R(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
void Store16(uint8_t* m, uint32_t va, uint32_t v) { m[va] = uint8_t(v >> 8), m[va + 1] = uint8_t(v); }
void StoreF(uint8_t* m, uint32_t va, float f) { Store(m, va, std::bit_cast<uint32_t>(f)); }
template <typename F>
void Timed(double& ms, F f) {
  const auto t = Clock::now();
  f();
  ms += std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
void Game(uint32_t address, std::initializer_list<uint64_t> r) {
  uint64_t regs[11] = {0, kStack};
  double floats[9] = {};
  std::copy(r.begin(), r.end(), regs + 3);
  ref_set(ctx, regs, floats);
  Timed(theirs, [&] { ref_run(address, ctx, A); });
}
// The same as the functions material.py puts at kCalls.
uint32_t Call(uint8_t* m, uint32_t object, uint32_t offset, uint32_t a, uint32_t b) {
  switch (Load(m, Load(m, object) + offset) - kCalls) {
    case 0: if (a != object) std::exit(1); return Load(m, object + 4);
    case 4: for (int i = 0; i < 4; ++i) Store(m, b + 4 * i, Load(m, object + 4 + 4 * i) ^ Load(m, a + 4)); return 0;
    case 8: Store(m, b, Load(m, object + 4)); return 0;
    case 12: return Load(m, object + 4);
  }
  std::printf("a call to nowhere\n"), std::exit(1);
}
void Same(const char* what) {
  for (const auto& [from, bytes] : {std::pair<uint32_t, uint32_t>{kDev, 0x8000}, {kHeap, kBytes}})
    if (std::memcmp(A + from, B + from, bytes))
      for (uint32_t i = 0; i < bytes; i += 4)
        if (Load(A, from + i) != Load(B, from + i))
          std::printf("%s: %08X: %08X, native %08X\n", what, from + i, Load(A, from + i), Load(B, from + i)), std::exit(1);
}
uint32_t next;
uint32_t New(uint32_t bytes) { const uint32_t at = next; next += (bytes + 31) & ~15u; return at; }
void Both(uint32_t va, uint32_t v) { Store(A, va, v), Store(B, va, v); }

void Device() {
  for (uint32_t i = 0; i < 0x8000; i += 4) Both(kDev + i, rnd());
  for (uint32_t i = 0; i < 40; ++i) Both(kDev + i, 0);  // the masks of what changed
  Both(kDev + 10908, R(0, 1) ? rnd() | 1 : 0), Both(kDev + 10912, 0);
  for (uint32_t s = 0; s < 26; ++s) Both(kDev + (s + 3138) * 4, 0);
  for (uint32_t s = 0; s < 28; ++s)
    for (uint8_t* m : {A, B}) m[kDev + 11932 + s] = uint8_t(s % 6), m[kDev + 11958 + s] = uint8_t(s % 14), m[kDev + 11984 + s] = uint8_t(15 - s % 14);
}
uint32_t NewTexture(uint8_t* m) {  // FTexture: +20 its filters, +24 its RHI texture, whose +8 is Direct3D's
  const uint32_t t = New(64), filters = New(32), rhi = New(16), d3d = New(64);
  Store(m, t + 20, filters), Store(m, t + 24, rhi), Store(m, rhi + 8, d3d);
  // Direct3D's numbers for the filters: point, linear, anisotropic; which of them is the small and which the large one.
  Store(m, filters + 4, R(0, 2) ? R(0, 2) : R(0, 7)), Store(m, filters + 8, R(0, 2) ? R(0, 2) : R(0, 7)), Store(m, filters + 12, R(0, 2));
  for (int i = 16; i <= 24; i += 4) Store(m, filters + i, R(0, 7));
  for (int i = 0; i < 64; i += 4) Store(m, d3d + i, rnd());
  return t;
}
void Parameter(uint8_t* m, uint32_t at, uint32_t most) { Store16(m, at, 0), Store16(m, at + 2, 16 * R(0, 220 - most / 16)), Store16(m, at + 4, R(0, 3) ? most : R(0, most)); }

void MaterialCase() {
  next = kHeap;
  uint8_t* m = A;
  for (uint32_t i = 0; i < kBytes; i += 4) Store(m, kHeap + i, rnd());
  const uint32_t tables = New(128), material = New(16), resource = New(128), context = New(32), parameters = New(128), view = New(512), family = New(64);
  Store(m, tables, kCalls), Store(m, tables + 12, kCalls + 4), Store(m, tables + 16, kCalls + 8), Store(m, tables + 96, kCalls + 12);
  Store(m, material, tables), Store(m, material + 4, R(0, 9) ? resource : 0);
  Store(m, resource, tables), Store(m, resource + 4, R(0, 1));
  Store(m, context, material), Store(m, context + 12, view), Store(m, view, family), StoreF(m, family + 56, 2.2f);
  uint32_t have[4];
  const uint32_t lists[4] = {60, 72, 84, 96};
  for (int l = 0; l < 4; ++l) {
    have[l] = R(0, 6);
    const uint32_t data = New(4 * 6 + 4);
    Store(m, resource + lists[l], data), Store(m, resource + lists[l] + 4, have[l]);
    for (uint32_t i = 0; i < have[l]; ++i) {
      const uint32_t e = New(32);
      Store(m, data + 4 * i, e), Store(m, e, tables);
      if (l >= 2) Store(m, e + 4, R(0, 5) ? NewTexture(m) : 0);
    }
  }
  Store(m, 0x833DD73C, NewTexture(m)), Store(m, 0x833DD760, NewTexture(m)), Store(B, 0x833DD73C, Load(m, 0x833DD73C)), Store(B, 0x833DD760, Load(m, 0x833DD760));
  for (int k = 0; k < 2; ++k) {
    const uint32_t n = R(0, 6), data = New(16 * 6 + 16);
    Store(m, parameters + 12 * k, data), Store(m, parameters + 12 * k + 4, n);
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t p = data + 16 * i;
      const int which = R(0, 7);
      m[p] = k ? (which == 7 ? 8 : which & 1 ? 16 : 32) : (which == 7 ? 16 : which & 1 ? 8 : 15);
      Store(m, p + 4, R(0, 6));
      if (k) Store16(m, p + 8, R(0, 15)), Store16(m, p + 10, R(0, 7) != 0);
      else Parameter(m, p + 8, m[p] == 8 ? 16 : 4);
    }
  }
  Parameter(m, parameters + 30, 64), Parameter(m, parameters + 36, 64), Parameter(m, parameters + 42, 64), Parameter(m, parameters + 48, 16), Parameter(m, parameters + 84, 4);
  Store16(m, parameters + 56, R(0, 3) == 0), Store16(m, parameters + 62, R(0, 3) == 0);
  if (next > kHeap + kBytes) std::printf("the heap is too small\n"), std::exit(1);
  std::memcpy(B + kHeap, A + kHeap, kBytes);
  for (int again = 0; again < 3; ++again) {
    Game(0x825DD2C0, {parameters, context});
    Timed(mine, [&] {
      SetMaterial(B, parameters, context, kStack - 64, [&](uint32_t o, uint32_t at, uint32_t a, uint32_t b) { return Call(B, o, at, a, b); },
                  [&](uint32_t s, uint32_t f, uint32_t t) { if (!SetTexture(B, s, f, t)) std::exit(1); },
                  [&](uint32_t p, uint32_t v) { Store(B, kDev + 0x7000, Load(B, kDev + 0x7000) + (p ^ v)); });
    });
    // What the look ahead writes down of it: reads only, and never something that is not there.
    uint32_t noted = 0;
    DescribeMaterial(B, parameters, context, kStack - 64, [&](uint32_t o, uint32_t at, uint32_t a, uint32_t b) { return Call(B, o, at, a, b); },
                     [&](uint32_t, uint32_t bytes) { noted += bytes; });
    if (!noted) std::printf("nothing noted\n"), std::exit(1);
    Same("a material");
  }
  for (uint32_t s = 0; s < 26; ++s) Both(kDev + (s + 3138) * 4, 0);  // the next case has other textures
}
void ConstantCase() {
  const uint32_t p = kHeap, from = kHeap + 64;
  for (uint32_t i = 0; i < 256; i += 4) Both(kHeap + i, rnd());
  const uint32_t most[] = {4, 16, 64, 64}, call[] = {0x822EC168, 0x822C8CD8, 0x822C8B90, 0x822EA4D8};
  const int k = R(0, 3), element = k == 1 ? R(0, 3) : 0;
  for (uint8_t* m : {A, B}) { auto keep = rnd; Parameter(m, p, k == 1 ? 64 : most[k]); if (m == A) rnd = keep; }
  Game(call[k], {p, from, uint64_t(element)});
  Timed(mine, [&] {
    if (k == 0) SetConstant<kPixel>(B, p, from, 4);
    if (k == 1) SetConstant<kPixel>(B, p, from, 16, element);
    if (k == 2) SetConstant<kPixel>(B, p, from, 64);
    if (k == 3) SetConstant<kVertex>(B, p, from, 64);
  });
  Same("a constant");
}
}  // namespace

int main(int, char** argv) {
  for (uint8_t** to : {&A, &B}) {
    *to = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
    FILE* f = std::fopen(argv[1], "rb");
    if (!f || std::fread(*to + 0x82000000, 1, 64 << 20, f) < 1000000) return std::printf("no program\n"), 1;
    std::fclose(f);
  }
  rnd.seed(uint32_t(std::atoi(argv[3])) + 1);
  ctx = ref_new();
  Both(kDevice, kDev), Both(0x833D7020, rnd()), Both(0x833D7024, rnd());
  // The game's buffer for a value that does not fill its last vector: there already.
  Both(0x833F61F0, Load(A, 0x833F61F0) | 1), Both(0x833F61E4, 0x60000000), Both(0x833F61E8, 4096), Both(0x833F61EC, 4096);
  long materials = 0, constants = 0;
  const auto end = Clock::now() + std::chrono::milliseconds(int(1000 * std::atof(argv[2])));
  double ta = 0, tb = 0;
  while (Clock::now() < end) {
    Device();
    for (int i = 0; i < 20; ++i) {
      MaterialCase(), ++materials;
      ta += theirs, tb += mine, theirs = mine = 0;
      for (int k = 0; k < 20; ++k) ConstantCase(), ++constants;
      theirs = mine = 0;
    }
  }
  std::printf("%ld materials set three times, %ld constants: all the same, bit by bit; this computer: a material %.1f times as fast (%.2f us)\n",
              materials, constants, ta / tb, tb * 1000 / materials / 3);
}
