// me2nx_sound_queue.h: which voices count, and what the output's queue does for a sound engine that is late.
//
// clang++ -std=c++20 -O2 -I app/me2nx_src tools/tests/sound_queue/test.cpp -o /tmp/t && /tmp/t   (on a Mac with the SDK's libc++)
#include <algorithm>
#include <cstdio>
#include <map>
#include <random>

#include "me2nx_sound_queue.h"

using me2nx::sound::Streams;

static int g_wrong = 0;
static void Check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok   " : "WRONG", what);
  g_wrong += !ok;
}

constexpr int64_t kMs = 1'000'000;

struct Sound {
  int silent = 0;      // passes that found no block
  int dry = 0;         // frames the device did not get
  double ready = 0.0;  // frames in the queue, on average
};

// Ten minutes of the SDK's PumpTick (switch_audio_system.cpp), one tick 5.33 ms, with XAudio2 (a pass a request, four of a block) and
// Wwise (two blocks at most, one more as soon as there are fewer; late() ms for each).
template <class Late>
Sound Play(size_t refill, bool told, Late late) {
  Streams streams;
  std::map<uint32_t, uint32_t> left{{0x1000, 2}};
  Sound s;
  size_t queue = 6;
  int passes = 4;
  double done = -1.0;
  const int ticks = 112'500;
  for (int i = 0; i < 3; ++i) streams.Given(0x1000, 0);
  for (int k = 0; k < ticks; ++k) {
    const double now = k * 16.0 / 3.0;
    uint32_t& blocks = left[0x1000];
    if (done >= 0 && now >= done) {
      ++blocks;
      done = -1.0;
      streams.Given(0x1000, int64_t(now * kMs));
    }
    if (blocks < 2 && done < 0) done = now + late();
    const int voice = told ? streams.Fewest(int64_t(now * kMs), [&](uint32_t v) { return left[v]; }) : -1;
    int ask = 0;
    if (!(voice == 0 && queue > 2)) {
      ask = queue <= 32;
      if (voice >= 2 && queue + 1 < refill) ++ask;
      if (queue < 2) ++ask;
    }
    for (; ask > 0; --ask, ++queue) {
      if (!blocks) {
        ++s.silent;
      } else if (--passes == 0) {
        passes = 4;
        --blocks;
        if (done < 0) done = now + late();
      }
    }
    if (k % 4 == 0) {
      const size_t got = std::min<size_t>(4, queue);
      s.dry += int(4 - got);
      queue -= got;
    }
    s.ready += double(queue) / ticks;
  }
  return s;
}

int main() {
  {
    Streams s;
    auto two = [](uint32_t) { return 2u; };
    Check(s.Fewest(0, two) == -1, "no voice: nothing to say");
    s.Given(0x10, 1 * kMs);
    s.Given(0x10, 2 * kMs);
    Check(s.Fewest(3 * kMs, two) == -1, "one sound of two blocks is not a stream");
    s.Given(0x10, 3 * kMs);
    Check(s.Fewest(4 * kMs, two) == 2, "a third block: a stream");
    for (int i = 0; i < 3; ++i) s.Given(0x20, 4 * kMs);
    Check(s.Fewest(5 * kMs, [](uint32_t v) { return v == 0x20 ? 0u : 2u; }) == 0, "the one that has the fewest counts");
    s.Gone(0x20);
    bool asked = false;
    Check(s.Fewest(5 * kMs, [&](uint32_t v) { return asked |= v == 0x20, 1u; }) == 1 && !asked, "a voice that is gone is not read");
    Check(s.Fewest(3 * kMs + Streams::kPlaysNs, two) == -1, "a stream that has ended does not count");
    for (int i = 0; i < 3; ++i) s.Given(0x20, 300 * kMs);
    Check(s.Fewest(301 * kMs, two) == 2, "a voice of the same address later is a new one");
    Check(s.Fewest(301 * kMs, [](uint32_t) { return 0xFFFFFFFFu; }) == Streams::kMost, "no count is above the most");
    for (uint32_t v = 1; v <= 40; ++v)
      for (int i = 0; i < 3; ++i) s.Given(v * 0x100, (302 + v) * kMs);
    asked = false;
    s.Fewest(343 * kMs, [&](uint32_t v) { return asked |= v == 0x2800, 1u; });
    Check(asked, "more voices than places: the newest has one");
  }
  std::mt19937 r(1);
  auto between = [&](double a, double b) { return std::uniform_real_distribution<>(a, b)(r); };
  auto good = [&] { return between(6, 8); };
  auto bad = [&] { return between(0, 1) < 0.02 ? between(25, 45) : between(6, 8); };
  const Sound a = Play(10, true, good), b = Play(0, false, bad), c = Play(10, true, bad), d = Play(0, false, good);
  std::printf("       on time: %d silent, %.0f ms ready (before: %d, %.0f ms)\n", a.silent, a.ready * 16 / 3, d.silent, d.ready * 16 / 3);
  std::printf("       one block in 50 is 25 to 45 ms late: %d silent, %d dry (before: %d)\n", c.silent, c.dry, b.silent);
  Check(a.silent == 0 && a.dry == 0 && a.ready * 16 / 3 < 65, "a sound engine in time: no gap, no more than 65 ms ready");
  Check(b.silent > 500, "late, before: gaps");
  Check(c.silent + c.dry <= 5, "late, now: none or nearly none");
  std::printf("%s\n", g_wrong ? "WRONG" : "all right");
  return g_wrong;
}
