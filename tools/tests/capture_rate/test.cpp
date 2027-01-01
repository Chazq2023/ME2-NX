// Scene captures in every second frame while the frames take too long (app/me2nx_src/me2nx_capture_rate.h):
// c++ -std=c++20 -I app/me2nx_src test.cpp
#include <cstdio>
#include "me2nx_capture_rate.h"
using me2nx::CaptureRate;
int bad = 0;
void Is(const char* what, int got, int want) {
  if (got != want) { ++bad; std::printf("WRONG %s: %d, not %d\n", what, got, want); }
}
int main() {
  CaptureRate r;
  uint64_t f = 100;
  float eye[3] = {0, 0, 0}, ahead[3] = {1, 0, 0}, aside[3] = {0, 1, 0};
  // 'n' frames that take 'with' ms with the capture and 'without' ms without it: how often it was drawn, and twice left out?
  int twice = 0;
  const auto run = [&](int n, double with, double without, uint32_t capture = 7) {
    int drawn = 0;
    bool before = false;
    for (int i = 0; i < n; ++i, ++f) {
      const bool skip = r.Skip(capture, f, eye, ahead);
      twice += skip && before, before = skip;
      drawn += !skip;
      r.Frame(skip ? without : with);
    }
    return drawn;
  };
  Is("fast frames: always", run(200, 25, 12), 200);
  run(20, 38, 24);
  Is("slow ones: every second", run(200, 38, 24), 100);
  Is("between the two: stays so", run(200, 29, 15), 100);
  run(200, 24, 10);
  Is("fast again: always", run(200, 24, 10), 200);
  for (int i = 0; i < 10; ++i) run(1, 200, 200), run(50, 25, 12);
  Is("single long frames change nothing", run(100, 25, 12), 100);
  run(40, 38, 24);
  r.Skip(7, f, eye, ahead) || (++f, true);
  Is("never twice in a row", twice, 0);
  run(2, 38, 24);
  while (r.Skip(7, f, eye, ahead)) ++f;  // drawn in f
  ++f; eye[0] = 5; Is("the camera moves a little", r.Skip(7, f, eye, ahead), 1);
  ++f; r.Skip(7, f, eye, ahead); ++f; Is("it turns", r.Skip(7, f, eye, aside), 0);
  ++f; eye[1] = 500; Is("it jumps", r.Skip(7, f, eye, aside), 0);
  ++f; Is("another capture", r.Skip(8, f, eye, aside), 0);
  f += 5; Is("not drawn in the frame before", r.Skip(8, f, eye, aside), 0);
  std::printf(bad ? "%d wrong\n" : "all right\n", bad);
  return bad != 0;
}
