// The counts the lens flares get (app/me2nx_src/me2nx_flare_counts.h): c++ -std=c++20 -I app/me2nx_src test.cpp
#include <cstdio>
#include "me2nx_flare_counts.h"
int main() {
  me2nx::FlareCounts c; int bad = 0;
  const auto is = [&](const char* what, uint32_t got, uint32_t want) {
    if (got != want) { ++bad; std::printf("WRONG %s: %u, not %u\n", what, got, want); }
  };
  constexpr uint32_t kVisible = 0x100000;
  is("a late first answer is dark", c.Take(1, 10, false, kVisible, 100), 0);
  is("measured", c.Take(1, 10, true, 37, 101), 37);
  is("late: the last count", c.Take(1, 10, false, kVisible, 102), 37);
  is("late again", c.Take(1, 10, false, kVisible, 116), 37);
  is("too long ago", c.Take(1, 10, false, kVisible, 117), 0);
  is("measured hidden", c.Take(1, 10, true, 0, 118), 0);
  is("late after hidden stays hidden", c.Take(1, 10, false, kVisible, 119), 0);
  is("another view", c.Take(2, 10, false, kVisible, 119), 0);
  c.Take(1, 11, true, 5, 119);
  is("another light", c.Take(1, 11, false, kVisible, 120), 5);
  for (uint32_t i = 0; i < 10000; ++i) c.Take(3, i, true, i, 200);
  is("after thousands of lights", c.Take(3, 9999, false, kVisible, 201), 9999);
  std::puts(bad ? "flare counts: WRONG" : "flare counts: ok"); return bad != 0;
}
