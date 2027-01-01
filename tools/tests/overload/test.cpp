// me2nx_overload.h: the level follows the work and comes to rest, what is left out does not flicker, a lamp's size makes sense.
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
    LeftOut<> o;
    std::mt19937 random(2);
    std::uniform_real_distribution<float> shake(0.97f, 1.03f);
    int changes = 0;
    bool was = false;
    for (int i = 0; i < 1000; ++i) {
      const bool now = o.Ask(0x83001230u, 0.01f * shake(random), 0.01f);
      changes += now != was, was = now;
    }
    Check(changes == 1 && was, "at the limit an object changes once");
    Check(!o.Ask(0x83001230u, 0.02f, 0.01f) && !o.Ask(0x83001230u, 0.011f, 0.01f), "clearly larger it comes back and stays");
    Check(!o.Ask(0x83001230u, 0.02f, 0.0f), "without a limit nothing is left out");
  }
  {
    const float eye[3] = {0, 0, 0};
    const Lamp lamp{{1000, 0, 0}, 300, 2, 4};
    const Object near{{1000, 100, 0}, {20, 20, 20}, 35}, edge{{1000, 300, 0}, {20, 20, 20}, 35}, beyond{{1000, 400, 0}, {20, 20, 20}, 35},
        wall{{1000, 0, 400}, {300, 300, 300}, 520};
    const float n = LampSize(lamp, near, eye, 1), e = LampSize(lamp, edge, eye, 1);
    std::printf("       in the light %.4f, at its edge %.4f, beyond %.4f, a wall %.4f\n", n, e, LampSize(lamp, beyond, eye, 1),
                LampSize(lamp, wall, eye, 1));
    Check(n > e && e > 0 && LampSize(lamp, beyond, eye, 1) == 0, "less at the lamp's edge, nothing beyond it");
    Check(LampSize(lamp, wall, eye, 1) > 0.1f, "a wall in its light stays");
    Check(LampSize(lamp, near, eye, 0.5f) > 1.9f * n, "zoomed in, more stays");
    const float there[3] = {990, 110, 0};
    Check(LampSize(lamp, near, there, 1) > 1e8f, "what the player stands at stays");
    Lamp dim = lamp;
    dim.brightness = 0.04f;
    Check(LampSize(dim, near, eye, 1) < 0.11f * n, "a hundredth of the light is a tenth of the size");
  }
  std::printf(g_wrong ? "%d WRONG\n" : "all right\n", g_wrong);
  return g_wrong != 0;
}
