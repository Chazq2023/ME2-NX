// app/me2nx_src/me2nx_gc_mark.h with its helper threads on a heap as large as the game's (65,000 objects): every pass must
// leave the same memory and the same list as one thread alone. gc_threads.sh builds and runs it, with ThreadSanitizer too.
#include <sys/mman.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>

#include "../../../app/me2nx_src/me2nx_gc_mark.h"

namespace {
uint8_t* base;
constexpr uint32_t kList = 0x100000, kHeap = 0x1000000, kSize = 0x8000000;
uint32_t count, own_calls;
void W(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(base + a, &v, 4); }
uint32_t R(uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); return __builtin_bswap32(v); }

struct Host {
  uint32_t ObjectList() const { return kList; }
  uint32_t ObjectCount() const { return count; }
  uint32_t PendingKill(uint32_t obj) { return R(obj + 12) & 1; }
  void BuildTokens(uint32_t cls) { W(cls + 12, R(cls + 12) | 0x1000); }
  // As the game's: an object still marked loses the mark and is added.
  void AddReferences(uint32_t obj, std::vector<uint32_t>& added) {
    ++own_calls;
    for (uint32_t i = 0; i < 3; ++i) {
      const uint32_t t = R(obj + 144 + i * 4);
      uint32_t* const word = reinterpret_cast<uint32_t*>(base + t + 8);
      const uint32_t flags = __builtin_bswap32(__atomic_load_n(word, __ATOMIC_RELAXED));
      if (!(flags & 2)) continue;
      __atomic_store_n(word, __builtin_bswap32(flags & ~2u), __ATOMIC_RELAXED);
      added.push_back(t);
    }
  }
};

me2nx::GcPass<Host> pass;
std::mutex m;
std::condition_variable cv;
uint64_t turn = 0;
bool stop = false;
void Helper(int index) {
  for (uint64_t seen = 0;;) {
    {
      std::unique_lock lock(m);
      cv.wait(lock, [&] { return stop || turn != seen; });
      if (stop) return;
      seen = turn;
    }
    pass.Help(index);
  }
}
}  // namespace

int main(int argc, char** argv) {
  const int objects = argc > 1 ? std::atoi(argv[1]) : 65000, rounds = argc > 2 ? std::atoi(argv[2]) : 200;
  base = static_cast<uint8_t*>(mmap(nullptr, kHeap + kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
  std::mt19937 r(7);
  constexpr uint32_t kClasses = 600, kVt = 0x1000;
  // Virtual tables: plain, with its own AddReferencedObjects, with an unusual IsPendingKill.
  for (uint32_t v = 0; v < 3; ++v) W(kVt + v * 256 + 56, v == 2 ? 9 : 1), W(kVt + v * 256 + 216, v == 1 ? 8 : 4);
  std::vector<uint32_t> all;
  uint32_t top = kHeap;
  const auto alloc = [&](uint32_t n) { const uint32_t a = top; top += (n + 15) & ~15u; return a; };
  for (int i = 0; i < objects; ++i) all.push_back(alloc(i < int(kClasses) ? 400 : 240 + r() % 300));
  std::shuffle(all.begin() + kClasses, all.end(), r);
  const auto any = [&] { return r() % 3 ? all[r() % all.size()] : 0; };
  for (int i = 0; i < objects; ++i) {
    const uint32_t o = all[i], cls = all[i < int(kClasses) ? 0 : 1 + r() % (kClasses - 1)], vt = r() % 20;
    W(o, kVt + (vt == 0 ? 256 : vt == 1 ? 512 : 0)), W(o + 52, cls);
    W(o + 8, r() % 40 ? 0 : 0x20000000), W(o + 12, (r() % 300 ? 0 : 0x4000) | (r() % 50 ? 0 : 1));
    for (uint32_t k = 0; k < 3; ++k) W(o + 144 + k * 4, all[r() % all.size()]);
    if (i < int(kClasses)) {
      const uint32_t t = alloc(64);
      W(o + 352, t);
      uint32_t n = 0;
      if (i) {
        for (uint32_t k = 0, refs = 1 + r() % 5; k < refs; ++k) W(t + 4 * n++, (1 + (r() % 8 == 0)) << 16 | (160 + 4 * k));
        W(t + 4 * n++, 3 << 16 | 184);
        W(t + 4 * n++, 7 << 16 | 200);
      }
      W(t + 4 * n, 6 << 16);
    } else {
      for (uint32_t k = 0; k < 5; ++k) W(o + 160 + 4 * k, any());
      const uint32_t n = r() % 4 ? 0 : r() % 12, list = alloc(4 * n + 4);
      W(o + 184, list), W(o + 188, n), W(o + 200, any());
      for (uint32_t k = 0; k < n; ++k) W(list + 4 * k, any());
    }
  }
  for (const uint32_t o : all) W(kList + 4 * count++, r() % 50 ? o : 0);
  if (top > kHeap + kSize) return std::puts("heap"), 2;

  me2nx::GcGlobals g;
  g.class_class = all[0], g.plain_kill = 1, g.actor_kill = 2, g.component_kill = 3, g.no_references = 4;
  g.permanent_low = all[5], g.permanent_high = all[5] + 100;
  const std::vector<uint8_t> before(base, base + top);
  std::vector<uint8_t> want;
  std::vector<uint32_t> want_lost, lost;
  Host host;
  std::vector<std::thread> helpers;
  double ms[2] = {}, best[2] = {1e9, 1e9};
  int threads = 0;
  for (int i = 0; i < rounds * 2; ++i) {
    const bool many = i >= rounds;
    if (i == rounds)
      for (int k = 1; k <= 3; ++k) helpers.emplace_back(Helper, k);
    std::memcpy(base, before.data(), before.size());
    const auto start = std::chrono::steady_clock::now();
    const me2nx::GcCounts c = pass.Run(base, g, host, lost, [&] {
      if (!many) return;
      { std::lock_guard lock(m); ++turn; }
      cv.notify_all();
    });
    const double t = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ms[many] += t / rounds, best[many] = std::min(best[many], t);
    if (many) threads += pass.Threads();
    if (i == 0) {
      want.assign(base, base + top), want_lost = lost;
      std::printf("%u objects, %u followed, %u references, %u cleared, %u own code, %zu unreachable\n", c.seen, c.followed,
                  c.references, c.cleared, c.own_code, lost.size());
    } else if (lost != want_lost || std::memcmp(base, want.data(), top)) {
      return std::printf("pass %d (%d threads): not the same\n", i, pass.Threads()), 1;
    }
  }
  { std::lock_guard lock(m); stop = true; }
  cv.notify_all();
  for (auto& t : helpers) t.join();
  std::printf("%d passes, all the same: %.1f ms alone (best %.1f), %.1f ms (best %.1f) with %.1f threads\n", rounds * 2, ms[0],
              best[0], ms[1], best[1], double(threads) / rounds);
}
