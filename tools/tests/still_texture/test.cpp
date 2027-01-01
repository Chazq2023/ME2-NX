// still_texture.h: how often a one-byte texture is read whole, and how long a change can go unseen.
//
// clang++ -std=c++20 -O2 -I app/src tools/tests/still_texture/test.cpp -o /tmp/t && /tmp/t   (on a Mac with the SDK's libc++)
#include <algorithm>
#include <cstdio>
#include <vector>

#include "renut_engine/gpu/render/still_texture.h"

using renut::gpu::StillTexture;

static int g_wrong = 0;
static void Check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok   " : "WRONG", what);
  g_wrong += !ok;
}

// A texture as the renderer checks it (render/textures.cpp, StillHash): `all` stands for its bytes, `lines` for those that are read
// when its lines are enough.
struct Texture {
  StillTexture still;
  unsigned bytes, name, all = 1, lines = 1, have = 1, whole = 0;
  unsigned long long unlocked = 0;
  bool Seen(unsigned long long frame) {  // one check; whether the GPU has what the game has after it
    if (!(still.LinesEnough(frame, bytes, name, unlocked) && lines == still.Lines())) {
      ++whole;
      if (still.Whole(frame, all == have)) still.Lines(uint64_t(lines));
      have = all;
    }
    return have == all;
  }
};

int main() {
  {
    Texture t{{}, 1 << 20, 5};
    for (unsigned f = 1; f <= 60; ++f) t.Seen(f);
    Check(t.whole == 60, "whole for 60 checks");
    for (unsigned f = 61; f <= 1860; ++f) t.Seen(f);
    std::printf("       then %u times in 1,800 frames\n", t.whole - 60);
    Check(t.whole - 60 <= 40 && t.whole - 60 >= 20, "then every 45 to 76 frames");
  }
  {
    Texture t{{}, 32 << 10, 5};
    for (unsigned f = 1; f <= 600; ++f) t.Seen(f);
    Check(t.whole == 600, "a small one always");
  }
  {
    // Another picture in the same memory: its lines tell at once.
    Texture t{{}, 1 << 20, 5};
    for (unsigned f = 1; f <= 200; ++f) t.Seen(f);
    t.all = t.lines = 2;
    Check(t.Seen(201), "other contents are seen in the same frame");
  }
  {
    // A letter between the lines, without a lock: seen late once, then each at once, as long as they come.
    Texture t{{}, 1 << 20, 5};
    for (unsigned f = 1; f <= 210; ++f) t.Seen(f);
    unsigned late = 0, f = 211;
    for (++t.all; !t.Seen(f); ++f) ++late;
    std::printf("       the first letter after %u frames\n", late);
    bool at_once = true;
    for (unsigned letter = 0; letter < 50; ++letter) {
      ++t.all, at_once &= t.Seen(++f);
      for (unsigned wait = 0; wait < 50; ++wait) t.Seen(++f);
    }
    Check(late <= 77 && at_once, "the next 50, 50 frames apart, at once");
  }
  {
    // With a lock: at once, also when it is not used in the frames after it.
    Texture t{{}, 1 << 20, 5};
    for (unsigned f = 1; f <= 200; ++f) t.Seen(f);
    ++t.all, t.unlocked = 205;
    Check(t.Seen(230), "written under a lock: at once");
    unsigned before = t.whole;
    for (unsigned f = 231; f < 400; ++f) t.Seen(f);
    Check(t.whole - before < 65, "and its lines are enough again later");
  }
  {
    // A level's textures, all first used in one frame: they do not all come due in one again.
    std::vector<Texture> all;
    for (unsigned i = 0; i < 64; ++i) all.push_back({{}, 256 << 10, 0x12345 + 65 * i});
    unsigned most = 0;
    for (unsigned f = 1; f < 2000; ++f) {
      unsigned n = 0;
      for (Texture& t : all) n -= t.whole, t.Seen(f), n += t.whole;
      if (f > 60) most = std::max(most, n);
    }
    std::printf("       of 64 at most %u in a frame\n", most);
    Check(most <= 12, "64 of them are spread");
  }
  std::printf(g_wrong ? "%d WRONG\n" : "all right\n", g_wrong);
  return g_wrong != 0;
}
