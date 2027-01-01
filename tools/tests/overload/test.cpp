// me2nx_overload.h: the level follows the work and comes to rest; a lamp's light, what it shows, and how it goes and comes.
//
// clang++ -std=c++20 -O2 -I app/me2nx_src tools/tests/overload/test.cpp -o /tmp/t && /tmp/t   (on a Mac with the SDK's libc++)
#include <cstdio>
#include <random>
#include <string>
#include <vector>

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
  const float eye[3] = {0, 0, 0};
  {
    const Lamp lamp{{1000, 100, 0}, 300, 2, 4};
    const Object near{{1000, 200, 0}, {20, 20, 20}, 35}, edge{{1000, 380, 0}, {20, 20, 20}, 35}, beyond{{1000, 500, 0}, {20, 20, 20}, 35},
        wall{{1000, 0, 400}, {300, 300, 300}, 520};
    const Light n = LightOn(lamp, near, eye), e = LightOn(lamp, edge, eye), b = LightOn(lamp, beyond, eye), w = LightOn(lamp, wall, eye);
    std::printf("       in the light %.3f (usually %.3f), at its edge %.3f, beyond %.3f, a wall %.3f (usually %.3f)\n", n.most, n.usual, e.most,
                b.most, w.most, w.usual);
    Check(n.most > e.most && e.most > 0 && b.most == 0 && b.usual == 0, "less at the lamp's edge, nothing beyond it");
    Check(w.most > 1 && w.usual == 0, "a lamp at a wall lights it, but who knows where");
    bool order = true;
    std::mt19937 random(3);
    std::uniform_real_distribution<float> at(-600, 600), small(1, 200);
    for (int i = 0; i < 200000; ++i) {
      Lamp l{{at(random), at(random), at(random)}, small(random) * 5, small(random) / 50, small(random) / 50};
      if (i & 1) {
        const float x = at(random), y = at(random), z = at(random), s = 1 / std::sqrt(x * x + y * y + z * z);
        l.spot = true, l.forward[0] = x * s, l.forward[1] = y * s, l.forward[2] = z * s, l.outer = small(random) / 210, l.widen = 1 / (1 - l.outer) * 2;
      }
      Object o{{at(random), at(random), at(random)}, {small(random), small(random), small(random)}, 0};
      o.radius = std::sqrt(o.half[0] * o.half[0] + o.half[1] * o.half[1] + o.half[2] * o.half[2]);
      const Light g = LightOn(l, o, eye);
      order &= g.usual >= 0 && g.most <= l.brightness && g.usual <= g.most;  // (not for a number that is none)
    }
    Check(order, "usual is never more than most, most never more than the lamp, for 200,000 lamps");
    Lamp spot{{1000, 0, 500}, 900, 2, 4, true, {0, 0, -1}, 0.9f, 20};
    const Object under{{1000, 0, 0}, {20, 20, 20}, 35}, beside{{1000, 400, 0}, {20, 20, 20}, 35}, cut{{1000, 240, 0}, {20, 20, 20}, 35};
    Check(LightOn(spot, under, eye).most > 0.5f && LightOn(spot, beside, eye).most == 0 && LightOn(spot, cut, eye).most > 0 &&
              LightOn(spot, cut, eye).usual < 0.05f * LightOn(spot, cut, eye).most, "a spot: under it, beside it, at its edge");
  }
  {
    // The clip of run 19: a crate five steps away, which only a dim lamp lights, and what the limit is at most.
    constexpr float kLimit = 0.050f;
    const Object crate{{400, 0, 0}, {60, 60, 45}, 96};
    const float size = SizeOf(crate, eye, 1);
    Check(Shows(size, 0.08f, 0.0f) > 2 * kLimit, "its only lamp stays, however dim");
    Check(Shows(size, 0.08f, 0.1f) > kLimit, "one of two alike stays");
    Check(Shows(size, 0.08f, 100.0f) < kLimit && Shows(size, 0.002f, 0.0f) < kLimit, "what a bright one drowns may go, or what is dark anyway");
    const float close = SizeOf({{250, 0, 0}, {60, 60, 45}, 96}, eye, 1);
    // Three lamps alike around it, on the player's side: each is a third of its light, so none goes.
    const Lamp around[3] = {{{200, 300, 200}, 900, 2, 1}, {{200, -300, 200}, 900, 2, 1}, {{100, 0, 300}, 900, 2, 1}};
    float all = 0;
    for (const Lamp& l : around) all += LightOn(l, crate, eye).usual;
    bool stay = true;
    for (const Lamp& l : around) {
      const Light g = LightOn(l, crate, eye);
      std::printf("       of three alike: most %.3f, usual %.3f, shows %.3f\n", g.most, g.usual, Shows(size, g.most, all - g.usual));
      stay &= Shows(size, g.most, all - g.usual) > kLimit;
    }
    Check(stay, "of three alike all stay");
    // A bright one beside it and a dim one far off: the dim one goes, the bright one stays.
    const Lamp bright{{250, 250, 200}, 900, 2, 3}, dim{{700, 900, 200}, 1200, 2, 0.5f};
    const Light b = LightOn(bright, crate, eye), d = LightOn(dim, crate, eye);
    std::printf("       bright %.3f shows %.3f, dim %.3f shows %.3f\n", b.most, Shows(size, b.most, d.usual), d.most, Shows(size, d.most, b.usual));
    Check(Shows(size, d.most, b.usual) < kLimit && Shows(size, b.most, d.usual) > 2 * kLimit, "the dim one of two goes, the bright one stays");
    Check(Shows(close, 0.15f, 100.0f) > kLimit, "near, every lamp stays");
    Check(SizeOf(crate, eye, 0.5f) > 1.9f * size, "zoomed in, it is larger");
    const float there[3] = {390, 10, 0};
    Check(SizeOf(crate, there, 1) == 2.0f, "at the player's nose the size is a number");
    Check(Shows(0.02f, 4.0f, 0.0f) < kLimit, "what is a few pixels large may go dark");
  }
  {
    Lit lit;
    const auto frame = [&](uint32_t f, std::initializer_list<float> lamps) {
      float before = -1;
      uint32_t lamp = 100;
      for (const float light : lamps) {
        Lit::One* const o = lit.At(7, 0x83001230u, f);
        if (o->lamp != ++lamp) o->now += light, o->lamp = lamp;
        before = o->known ? o->before : -1;
      }
      return before;
    };
    Check(frame(1, {1, 2}) == -1 && frame(2, {1, 2, 4}) == 3 && frame(3, {1}) == 7 && frame(4, {1}) == 1, "the light of the frame before");
    Check(frame(20, {1}) == -1 && lit.At(7, 0x83005550u, 21)->known == false, "nothing of long ago, nor of another object");
    Check(lit.At(1u << 20, 1, 1) == nullptr, "a number that cannot be");
  }
  {
    Parts p;
    std::mt19937 random(2);
    std::uniform_real_distribution<float> shake(0.97f, 1.03f);
    Check(p.Ask(9, 1, 0.0f, 0.01f, false) == 3 && p.Ask(9, 2, 0.0f, 0.01f, true) == 0, "new and not known yet: whole, then at once as it should be");
    Check(p.Ask(8, 1, 0.5f, 0.01f, true) == 3, "new and known");
    std::string down, up;
    for (uint32_t f = 2; f < 12; ++f) down += char('0' + p.Ask(8, f, 0.001f, 0.01f, true)), p.Ask(8, f, 0.001f, 0.01f, true);
    for (uint32_t f = 12; f < 28; ++f) up += char('0' + p.Ask(8, f, 0.5f, 0.01f, true));
    std::printf("       going %s, coming %s\n", down.c_str(), up.c_str());
    Check(down == "2221110000" && up == "1111111222222333", "it goes and comes in steps, once a frame");
    int changes = 0;
    uint32_t was = 3;
    for (uint32_t f = 30; f < 1030; ++f) {
      const uint32_t now = p.Ask(7, f, 0.01f * shake(random), 0.01f, true);
      changes += now != was, was = now;
    }
    Check(changes <= 3 && was == 0, "at the limit it goes once");
    for (uint32_t f = 1030; f < 1060; ++f) was = p.Ask(7, f, 0.0f, 0.0f, true);
    Check(was == 3, "without a limit everything comes back");
    // As many as in the widest fight: nobody takes another's place, so nothing jumps.
    int jumps = 0;
    std::vector<uint32_t> last(3000, 9);
    for (uint32_t f = 2000; f < 2040; ++f)
      for (uint32_t i = 0; i < 1500; ++i) {
        const uint32_t now = p.Ask((i % 40) << 18 | (i * 37 % 4000 + 1), f, f < 2020 ? 0.5f : 0.001f, 0.01f, true);
        jumps += last[i] != 9 && now + 1 < last[i], last[i] = now;
      }
    std::printf("       jumps with 1,500 lamps on objects: %d\n", jumps);
    Check(jumps < 15, "1,500 of them have room");
  }
  std::printf(g_wrong ? "%d WRONG\n" : "all right\n", g_wrong);
  return g_wrong != 0;
}
