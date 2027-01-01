// ME1-NX (2026-12-30): the guest's clock (sdk/src/core/clock.cpp) against the host ticks it is made of: exact, never back, in
// one thread and in six. bash tools/tests/guest_clock/run.sh
#include <rex/chrono/clock.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <chrono>
using rex::chrono::Clock;
extern bool FLAGS_clock_nonblocking;
std::atomic<uint64_t> T{19200000};
std::atomic<bool> real{false};
uint64_t Now() { return std::chrono::steady_clock::now().time_since_epoch().count() * 192 / 10000; }
uint64_t Clock::host_tick_count_platform() { return real ? Now() : T.load(); }
uint64_t Clock::host_tick_frequency_platform() { return 19200000; }
uint64_t Clock::QueryHostSystemTime() { return 1; }
uint64_t Clock::QueryHostUptimeMillis() { return 1; }
int bad = 0;
void Check(bool ok, const char* what) { if (!ok) ++bad; printf("%s %s\n", ok ? "ok  " : "BAD ", what); }
int main() {
  Clock::set_guest_tick_frequency(50000000);
  const uint64_t t0 = T, g0 = Clock::QueryGuestTickCount();
  Check(g0 == 0, "starts at 0");
  // One thread: exactly floor(ticks * 125 / 48), whatever the steps.
  bool exact = true, mono = true; uint64_t last = 0;
  for (int i = 0; i < 3000000; ++i) {
    const uint64_t r = rand() % 100;
    T += r < 60 ? rand() % 4 : r < 95 ? rand() % 2000 : rand() % 400000;
    const uint64_t g = Clock::QueryGuestTickCount();
    if (g != (T - t0) * 125 / 48) exact = false;
    if (g < last) mono = false;
    last = g;
  }
  Check(exact, "exact after 3,000,000 reads"); Check(mono, "never back");
  // Asleep for a minute: 250 ms.
  const uint64_t before = Clock::QueryGuestTickCount(); T += 19200000ull * 60;
  const uint64_t nap = Clock::QueryGuestTickCount() - before;
  Check(nap >= 12500000 - 50000 && nap <= 12500000 + 50000 + 5, "a nap counts as 250 ms"); printf("     %.3f ms\n", nap / 50000.0);
  // Frequency changed: no jump.
  const uint64_t a = Clock::QueryGuestTickCount(); Clock::set_guest_tick_frequency(49875000);
  Check(Clock::QueryGuestTickCount() - a <= 1, "no jump when the speed changes"); Clock::set_guest_tick_frequency(50000000);
  // Threads, the real clock: what a thread reads never goes back, nor below what another had read before.
  T = 0; real = true; Clock::QueryGuestTickCount();
  std::atomic<uint64_t> seen{0}; std::atomic<int> back{0}, cross{0}; std::atomic<uint64_t> n{0};
  const uint64_t h1 = Now(), g1 = Clock::QueryGuestTickCount();
  std::vector<std::thread> th;
  for (int k = 0; k < 6; ++k) th.emplace_back([&] {
    uint64_t l = 0, c = 0; const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < end) for (int i = 0; i < 200; ++i, ++c) {
      const uint64_t s = seen.load(std::memory_order_acquire);
      const uint64_t g = Clock::QueryGuestTickCount();
      if (g < l) ++back; if (g < s) ++cross; l = g;
      uint64_t e = s; while (e < g && !seen.compare_exchange_weak(e, g, std::memory_order_release)) {}
    }
    n += c; });
  for (auto& t : th) t.join();
  Check(back == 0, "6 threads: never back in a thread"); Check(cross == 0, "6 threads: never behind another thread");
  const double hs = double(Now() - h1) / 19200000, gs = double(Clock::QueryGuestTickCount() - g1) / 50000000;
  Check(std::abs(hs - gs) < 0.0005, "6 threads: as long as the host's clock"); printf("     %.6f s, %.6f s, %llu reads, back %d cross %d\n", hs, gs, (unsigned long long)n, back.load(), cross.load());
  return bad != 0;
}
