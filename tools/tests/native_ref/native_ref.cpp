// The other half of native_ref.py: lays out the same numbers twice, runs the game's function on one and the native one on
// the other.
#include <sys/mman.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "../../../app/me2nx_src/me2nx_reverb.h"

struct PPCContext;
extern "C" PPCContext* ref_new();
extern "C" void ref_set(PPCContext*, const uint64_t*, const double*);
extern "C" uint64_t ref_r3(PPCContext*);
extern "C" void ref_run(uint32_t, PPCContext*, uint8_t*);
// What the converted code wants of the SDK on a computer: its check that a constant is what the program has there.
extern "C" volatile unsigned long long g_rex_ro_checked;
volatile unsigned long long g_rex_ro_checked = 0;
extern "C" void RexRoMismatch(unsigned address) noexcept {
  std::printf("the constant at %08X is another\n", address);
  std::exit(1);
}
namespace rex {
unsigned long RegisterLogCategory(const char*) { return 0; }
struct LogCategoryId {
  unsigned value;
};
void* GetLoggerRaw(LogCategoryId) { return nullptr; }
namespace syscount {
void Census(unsigned, unsigned long long) {}
unsigned long CensusSite(unsigned) { return 0; }
}  // namespace syscount
}  // namespace rex

using namespace me2nx::sound;
using Clock = std::chrono::steady_clock;

namespace {
constexpr uint32_t kHeap = 0x40000000, kStack = 0x70010000;
uint8_t *A, *B;
PPCContext* ctx;
std::mt19937 rnd(7);
double theirs = 0, mine = 0;  // ms

uint32_t R(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }
float U(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rnd); }

struct Test {
  const char* name;
  double allowed;  // how far apart
  long samples = 0, same = 0;
  double worst = 0;
  void Compare(uint32_t va, uint32_t n, const char* what, bool take_over = false, double more = 0) {
    for (uint32_t i = 0; i < n; ++i) {
      const float p = LoadF(A, va + 4 * i), q = LoadF(B, va + 4 * i);
      const double d = std::fabs(double(p) - q);
      ++samples, same += Load(A, va + 4 * i) == Load(B, va + 4 * i), worst = std::max(worst, d);
      if (!(d <= std::max(allowed, more))) {
        std::printf("%s: %s, number %u of %u: %.9g, native %.9g\n", name, what, i, n, p, q);
        std::exit(1);
      }
    }
    if (take_over) std::memcpy(B + va, A + va, 4 * n);
  }
  void Whole(uint32_t va, uint32_t n, const char* what) {
    for (uint32_t i = 0; i < n; i += 4)
      if (Load(A, va + i) != Load(B, va + i)) {
        std::printf("%s: %s + %u: %08X, native %08X\n", name, what, i, Load(A, va + i), Load(B, va + i));
        std::exit(1);
      }
  }
};
void Copy(uint32_t bytes) { std::memcpy(B + kHeap, A + kHeap, bytes); }
void Sound(uint8_t* m, uint32_t va, uint32_t n, float loud) {
  for (uint32_t i = 0; i < n; ++i) StoreF(m, va + 4 * i, U(-loud, loud));
}
template <typename F>
void Timed(double& ms, F f) {
  const auto t = Clock::now();
  f();
  ms += std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
uint32_t Game(uint32_t address, std::initializer_list<uint64_t> r, std::initializer_list<double> f = {}) {
  uint64_t regs[11] = {0, kStack};
  double floats[9] = {};
  std::copy(r.begin(), r.end(), regs + 3), std::copy(f.begin(), f.end(), floats + 1);
  ref_set(ctx, regs, floats);
  Timed(theirs, [&] { ref_run(address, ctx, A); });
  return uint32_t(ref_r3(ctx));
}

void ResampleCase(Test& t) {
  const int ch = R(1, 2);
  const uint32_t have = R(0, 3) ? R(1, 1500) : R(1, 20), room = R(0, 1) ? 1024 : R(1, 1024), speed = R(0, 2) ? R(1 << 14, 1 << 17) : R(1, 1 << 20);
  const uint32_t in = kHeap, out = kHeap + 0x40, st = kHeap + 0x80, data = kHeap + 0x1000 + 2 * ch * R(0, 7), to = kHeap + 0x10000;
  for (uint32_t i = 0; i < 0x3000; i += 4) Store(A, kHeap + 0x1000 + i, rnd());
  Store(A, in, data), Store16(A, in + 12, have), Store16(A, in + 14, have), Store(A, out, to), Store16(A, out + 12, 1024), Store16(A, out + 14, 0);
  Store(A, st, rnd()), Store(A, st + 24, 0), Store(A, st + 28, 0), Store(A, st + 32, R(0, 1) ? rnd() & 0xFFFF : 0), Store(A, st + 36, speed);
  Copy(0x12000);
  for (int k = 0; k < 3; ++k) {
    const uint32_t x = Game(ch == 1 ? 0x82E4A188 : 0x82E4A510, {in, out, room, st});
    uint32_t y = 0;
    Timed(mine, [&] { y = ch == 1 ? Resample<1>(B, in, out, room, st) : Resample<2>(B, in, out, room, st); });
    if (x != y) std::printf("%s: says %u, native %u\n", t.name, x, y), std::exit(1);
    t.Whole(kHeap, 0x100, "what it keeps");
    t.Compare(to, 2048, "samples", true);
    for (uint8_t* m : {A, B}) {
      if (x == 45) Store(m, st + 28, 0), Store16(m, out + 14, 0);
      if (!Load16(m, in + 14)) Store(m, st + 24, 0), Store16(m, in + 14, have);
    }
  }
}

void MixCase(Test& t) {
  const uint32_t self = kHeap, from = kHeap + 0x1000, to = kHeap + 0x3000;
  Sound(A, from, 1040, 1), Sound(A, to, 1040, 1), Store16(A, self + 8, R(0, 1) ? 1024 : R(0, 1024));
  Copy(0x5000);
  const float volume = R(0, 2) ? U(-1, 1) : 0.0f, step = R(0, 1) ? U(-1, 1) / 1024 : 0.0f;
  Game(0x82E40AD0, {self, from, to}, {volume, step});
  Timed(mine, [&] { Mix(B, from, to, Load16(B, self + 8), volume, step); });
  t.Compare(to, 1040, "samples");
}

void LinesCase(Test& t) {
  const uint32_t unit = kHeap, in = kHeap + 0x1000, outs[3] = {kHeap + 0x2000, kHeap + 0x3000, kHeap + 0x4000};
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t length = R(0, 4) ? R(300, 4000) : R(5, 90), keep = unit + 48 + 12 * i;
    Store(A, unit + 12 * i, length), Store(A, unit + 12 * i + 4, kHeap + 0x10000 + 0x8000 * i), Store(A, unit + 12 * i + 8, R(0, length - 1));
    Sound(A, kHeap + 0x10000 + 0x8000 * i, length, 0.2f);
    const float damp = U(0.0f, 0.6f), gain = U(0.5f, 0.95f);  // of a room: what goes round gets less
    StoreF(A, keep, U(-0.1f, 0.1f)), StoreF(A, keep + 4, gain * (1 - damp)), StoreF(A, keep + 8, -damp);
  }
  Copy(0x30000);
  for (int block = 0; block < 24; ++block) {
    const uint32_t frames = R(0, 3) ? 256 : R(1, 256);
    Sound(A, in, 256, block < 12 ? 0.5f : 0.0f);
    for (uint32_t o : outs) Sound(A, o, 256, 0.1f);
    std::memcpy(B + in, A + in, 0x4000);
    Game(0x82E86220, {unit, in, outs[0], outs[1], outs[2], frames});
    Timed(mine, [&] { EchoLines(B, unit, in, outs, frames); });
    for (uint32_t o : outs) t.Compare(o, 256, "samples");
    for (uint32_t i = 0; i < 4; ++i) t.Whole(unit + 12 * i, 12, "place"), t.Compare(unit + 48 + 12 * i, 3, "filter");
  }
  for (uint32_t i = 0; i < 4; ++i) t.Compare(kHeap + 0x10000 + 0x8000 * i, 4000, "line");
}

void FirstCase(Test& t) {
  const uint32_t state = kHeap, ring = kHeap + 0x1000, in = kHeap + 0x40000, outs[2] = {kHeap + 0x41000, kHeap + 0x42000};
  const uint32_t length = 4 * R(300, 6000), at = 4 * R(0, length / 4 - 1);
  Store(A, state, length), Store(A, state + 4, ring), Store(A, state + 8, at);
  Sound(A, ring, length, 0.5f);
  for (uint32_t s = 0; s < 2; ++s) {
    const uint32_t count = R(1, 64);
    uint32_t first = 0, next = 0;
    std::vector<uint32_t> back(count);  // how long ago, longest or shortest first as the game has them: the next to wrap in turn
    for (uint32_t& b : back) b = 4 * R(1, length / 4 - 1);
    std::sort(back.begin(), back.end());
    back.erase(std::unique(back.begin(), back.end()), back.end());
    for (uint32_t i = 0; i < back.size(); ++i) {
      const uint32_t place = (at + length - back[i]) % length;
      Store16(A, state + 524 + 128 * s + 2 * i, place), StoreF(A, state + 12 + 256 * s + 4 * i, U(-0.3f, 0.3f));
      if (place >= first) first = place, next = i;
    }
    Store16(A, state + 780 + 2 * s, next), Store16(A, state + 784 + 2 * s, uint32_t(back.size()));
  }
  Copy(0x43000);
  for (int block = 0; block < 24; ++block) {
    const uint32_t frames = R(0, 3) ? 256 : 4 * R(1, 64);
    Sound(A, in, 256, 0.5f), std::memcpy(B + in, A + in, 1024);
    Game(0x82E85600, {state, in, outs[0], outs[1], frames});
    bool did = false;
    Timed(mine, [&] { did = FirstEchoes(B, state, in, outs, frames); });
    if (!did) std::printf("%s: not done\n", t.name), std::exit(1);
    t.Whole(state, 788, "what it keeps");
    for (uint32_t o : outs) t.Compare(o, frames, "samples");
  }
  t.Whole(ring, 4 * length, "ring");
}

void EchoMixCase(Test& t) {
  const uint32_t to = kHeap, a = kHeap + 0x1000, b = kHeap + 0x2000, frames = R(0, 2) ? 256 : R(1, 256);
  for (uint32_t p : {to, a, b}) Sound(A, p, 300, 1);
  Copy(0x3000);
  const bool same = R(0, 1);
  float from[3], until[3];
  for (int i = 0; i < 3; ++i) from[i] = U(0, 1), until[i] = same ? from[i] : U(0, 1);
  Store(A, kStack + 92, frames);
  Game(0x82E86A78, {to, a, b}, {from[0], until[0], from[1], until[1], from[2], until[2]});
  Timed(mine, [&] { MixEcho(B, to, a, b, frames, from, until); });
  t.Compare(to, 300, "samples");
}

void LimitCase(Test& t) {
  const uint32_t self = kHeap, kept = kHeap + 0x100, mix = kHeap + 0x200, settings = kHeap + 0x300, wait = kHeap + 0x1000, data = kHeap + 0x10000;
  const uint32_t length = R(1, 900), room = R(0, 1) ? 1024 : 256;
  Store(A, self + 32, length), Store(A, self + 36, kept), Store(A, self + 40, wait), Store(A, self + 44, R(0, length - 1)), A[self + 64] = 0;
  StoreF(A, kept, R(0, 1) ? 0.0f : U(0, 12)), StoreF(A, kept + 4, R(0, 1) ? 0.0f : U(0, 2)), Store(A, kept + 8, R(0, length));
  Sound(A, wait, 6 * length, 1);
  Store(A, mix, data), Store16(A, mix + 12, room);
  StoreF(A, settings, U(-20, 0)), StoreF(A, settings + 4, U(1, 50)), StoreF(A, settings + 8, U(0.5f, 0.999f)), StoreF(A, settings + 12, U(0.9f, 0.9999f));
  Copy(0x20000);
  for (int block = 0; block < 16; ++block) {
    const uint32_t frames = R(0, 3) ? room : R(0, room);
    const float loud = std::pow(10.0f, U(-4, 0.5f)) * (R(0, 9) ? 1.0f : 0.0f);
    Store16(A, mix + 14, frames), Store16(B, mix + 14, frames);
    for (uint32_t s = 0; s < 6; ++s) Sound(A, data + 4 * room * s, room, loud * U(0, 1));
    std::memcpy(B + data, A + data, 24 * room);
    Game(0x82E7FF00, {self, mix, settings});
    Timed(mine, [&] { Limit(B, self, mix, settings); });
    t.Compare(data, 6 * room, "samples"), t.Compare(kept, 2, "what it keeps (dB)", false, 1e-3), t.Whole(kept + 8, 4, "how long");
    t.Whole(self, 80, "place"), t.Whole(wait, 24 * length, "what waits");
    std::memcpy(B + kept, A + kept, 8);
  }
}
}  // namespace

int main(int, char** argv) {
  const auto memory = [&] {
    auto* m = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
    std::FILE* f = std::fopen(argv[1], "rb");
    if (!f || !std::fread(m + 0x82000000u, 1, 32 << 20, f)) std::perror(argv[1]), std::exit(1);
    std::fclose(f);
    return m;
  };
  A = memory(), B = memory(), ctx = ref_new();
  struct { Test test; void (*run)(Test&); } const tests[] = {
      {{"another speed", 1e-6}, ResampleCase}, {{"a sound added", 1e-6}, MixCase},        {{"echo lines", 2e-5}, LinesCase},
      {{"first echoes", 1e-5}, FirstCase},     {{"echo added", 5e-5}, EchoMixCase},       {{"limiter", 1e-4}, LimitCase}};
  int number = 0;
  for (auto [test, run] : tests) {
    if (number++ != std::atoi(argv[3])) continue;
    const auto end = Clock::now() + std::chrono::duration<double>(std::atof(argv[2]));
    long cases = 0;
    theirs = mine = 0;
    for (; Clock::now() < end; ++cases) run(test);
    std::printf("%-14s %7ld cases, %10ld numbers, %5.1f %% the same bits, furthest apart %.1e; this computer: %.1f times as fast\n", test.name, cases,
                test.samples, 100.0 * test.same / test.samples, test.worst, theirs / mine);
    std::fflush(stdout);
  }
}
