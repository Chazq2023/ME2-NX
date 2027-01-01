// me2nx_overload.h: the level follows the work and comes to rest.
//
// clang++ -std=c++20 -O2 -I app/me2nx_src tools/tests/overload/test.cpp -o /tmp/t && /tmp/t   (on a Mac with the SDK's libc++)
#include <cstdio>
#include <random>

#include "me2nx_overload.h"

using namespace me2nx::overload;

static int g_wrong = 0;
static void Check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok   " : "WRONG", what);
  g_wrong += !ok;
}

int main() {
  {
    Level l;
    for (int i = 0; i < 300; ++i) l.Frame(25.0 + (i % 40 == 7 ? 90.0 : 0.0));
    Check(l.Get() == 0.0f, "single long frames are no overload");
  }
  {
    // A fight: 42 ms of work, of which the level takes away up to 14. It has to come down to a frame's time and stay there.
    Level l;
    std::mt19937 random(1);
    std::normal_distribution<double> noise(0.0, 1.2);
    double work = 0.0, sum = 0.0, low = 1.0, high = 0.0;
    int fast = -1;
    for (int i = 0; i < 600; ++i) {
      work = 42.0 - 14.0 * l.Get() + noise(random);
      if (fast < 0 && work < 31.5) fast = i;
      if (i >= 300) sum += work, low = std::min(low, double(l.Get())), high = std::max(high, double(l.Get()));
      l.Frame(work);
    }
    std::printf("       31.5 ms after %d frames; then %.1f ms, the level between %.2f and %.2f\n", fast, sum / 300, low, high);
    Check(fast >= 0 && fast < 25 && sum / 300 < 31.5 && high - low < 0.25, "a fight's frames come down and the level rests");
    int down = 0;
    while (l.Get() > 0.0f && down < 1000) l.Frame(20.0), ++down;
    Check(down > 60 && down < 200, "back to the whole picture in two to seven seconds after it");
  }
  {
    Sizes s;
    for (const float size : {0.0f, 0.0019f, 0.002f, 0.05f, 0.2f, 7.0f}) s.Count(size);
    Check(s.number[0] == 2 && s.number[1] == 1 && s.number[7] == 1 && s.number[Sizes::kCount - 1] == 2, "sizes, for the log");
  }
  std::printf(g_wrong ? "%d WRONG\n" : "all right\n", g_wrong);
  return g_wrong != 0;
}
