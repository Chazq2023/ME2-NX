// What a late occlusion answer is replaced with (app/me2nx_src/me2nx_occlusion_history.h):
// c++ -std=c++20 -I app/me2nx_src test.cpp
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include "me2nx_occlusion_history.h"
using me2nx::OcclusionHistory;
using Known = OcclusionHistory::Known;
int bad = 0;
void Is(const char* what, Known got, Known want) {
  if (got != want) { ++bad; std::printf("WRONG %s: %d, not %d\n", what, int(got), int(want)); }
}
int main() {
  constexpr int kSteady = OcclusionHistory::kSteady;
  std::map<uint64_t, int> gpu;  // the answers that are there by the next frame
  const auto ask = [&](uint64_t seq) { const auto it = gpu.find(seq); return it == gpu.end() ? -1 : it->second; };
  {
    auto h = std::make_unique<OcclusionHistory>();
    Is("never asked for", h->Late(8, 100, 1, ask), Known::kNothing);
    Is("read twice", h->Late(8, 100, 1, ask), Known::kNothing);
    for (int i = 1; i < kSteady; ++i) h->Answered(12, 200 + i, 10 + i, false, ask);
    Is("hidden for less long", h->Late(12, 200 + kSteady, 90, ask), Known::kNothing);
    for (int i = 0; i < kSteady; ++i) h->Answered(16, 300 + i, 100 + i, false, ask);
    Is("hidden for long", h->Late(16, 300 + kSteady, 150, ask), Known::kSteadyHidden);
    Is("hidden for long, read twice", h->Late(16, 300 + kSteady, 150, ask), Known::kSteadyHidden);
    gpu[150] = 0;
    Is("late again, hidden in between", h->Late(16, 301 + kSteady, 151, ask), Known::kSteadyHidden);
    gpu[151] = 1;
    Is("late again, visible in between", h->Late(16, 302 + kSteady, 152, ask), Known::kVisible);
    gpu[152] = 0;
    Is("hidden once after that", h->Late(16, 303 + kSteady, 153, ask), Known::kNothing);
    for (int i = 0; i < kSteady; ++i) h->Answered(20, 400 + i, 200 + i, false, ask);
    Is("away for a frame", h->Late(20, 401 + kSteady, 250, ask), Known::kNothing);
    for (int i = 0; i < kSteady; ++i) h->Answered(24, 500 + i, 300 + i, false, ask);
    h->Late(24, 500 + kSteady, 350, ask);
    Is("the answer in between is not there either", h->Late(24, 501 + kSteady, 351, ask), Known::kNothing);
    for (int i = 0; i < kSteady; ++i) h->Answered(28, 600 + i, 400 + i, false, ask);
    h->Late(28, 600 + kSteady, 450, ask);
    h->Answered(28, 600 + kSteady, 450, true, ask);  // waited for
    Is("waited for: visible", h->Late(28, 601 + kSteady, 451, ask), Known::kVisible);
    for (int i = 0; i < 3 * kSteady; ++i) h->Answered(32, 700 + i, 500 + i, i % 5 == 0, ask);
    Is("blinks", h->Late(32, 700 + 3 * kSteady, 590, ask), Known::kNothing);
  }
  // Random objects, changing now and then, with a GPU that is late in some stretches: "hidden" is only said about an object
  // hidden in the kSteady questions before; and one that comes into view is held back for one read, never two.
  auto h = std::make_unique<OcclusionHistory>();
  std::mt19937 rng(7);
  constexpr int kObjects = 1500, kFrames = 700;
  struct Object { bool visible; int since; int held; bool asked; };
  std::map<uint32_t, Object> objects;
  for (int i = 0; i < kObjects; ++i) objects[0x40000000u + 0x90u * uint32_t(i)] = {rng() % 2 == 0, 0, 0, false};
  gpu.clear();
  uint64_t seq = 1000, late = 0, hidden = 0, held = 0, steady = 0;
  bool behind = false;
  for (int f = 1000; f < 1000 + kFrames; ++f) {
    if (rng() % 40 == 0) behind = !behind;
    std::map<uint64_t, int> next;
    for (auto& [address, o] : objects) {
      if (rng() % 200 == 0) { o.visible = !o.visible; o.since = 0; }
      ++o.since;  // the questions with this answer, this one included
      ++seq;
      next[seq] = o.visible;
      if (behind || rng() % 50 == 0) {
        ++late;
        steady += !o.visible && o.since > kSteady;
        const Known k = h->Late(address, f, seq, ask);
        if (k == Known::kSteadyHidden) {
          ++hidden;
          if (o.visible) { ++held; if (++o.held > 1) { ++bad; std::puts("WRONG held back twice"); } }
          else if (o.since <= kSteady) { ++bad; std::puts("WRONG hidden too early"); }
        } else {
          o.held = 0;
        }
      } else {
        h->Answered(address, f, seq, o.visible, ask);
        o.held = 0;
      }
    }
    gpu = std::move(next);
  }
  std::printf("%llu late, %llu of %llu steadily hidden ones said hidden, %llu held back a frame\n", (unsigned long long)late,
              (unsigned long long)(hidden - held), (unsigned long long)steady, (unsigned long long)held);
  if (hidden - held < steady * 95 / 100) { ++bad; std::puts("WRONG too few"); }
  std::puts(bad ? "occlusion history: WRONG" : "occlusion history: ok");
  return bad != 0;
}
