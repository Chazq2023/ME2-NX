// What a late answer to one of Umbra's questions is replaced with (app/me2nx_src/me2nx_umbra_history.h):
// c++ -std=c++20 -I app/me2nx_src test.cpp
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <vector>
#include "me2nx_umbra_history.h"
using me2nx::UmbraHistory;
int bad = 0;
void Is(const char* what, bool got, bool want) {
  if (got != want) { ++bad; std::printf("WRONG %s: %d, not %d\n", what, got, want); }
}
int main() {
  constexpr int kSteady = UmbraHistory::kSteady;
  std::map<uint64_t, int> gpu;
  const auto ask = [&](uint64_t seq) { const auto it = gpu.find(seq); return it == gpu.end() ? -1 : it->second; };
  const float eye[3] = {100, 200, 300}, near[3] = {110, 200, 300}, far[3] = {900, 200, 300};
  const float ahead[3] = {1, 0, 0}, back[3] = {-1, 0, 0};
  auto h = std::make_unique<UmbraHistory>();
  uint64_t f = 1000;
  const auto hide = [&](uint32_t o, int n) { for (int i = 0; i < n; ++i) h->Answered(o, f++, false, ask); };
  Is("the first camera", h->Camera(7, eye, ahead), true);
  Is("the camera moves a little", h->Camera(7, near, ahead), false);
  Is("never asked for", h->Hidden(5, f, ask), false);
  hide(5, kSteady - 1); Is("hidden for less long", h->Hidden(5, f, ask), false);
  hide(5, 1); Is("hidden for long", h->Hidden(5, f, ask), true);
  Is("the last answer three frames ago", h->Hidden(5, f + UmbraHistory::kRecent - 1, ask), true);
  Is("and four", h->Hidden(5, f + UmbraHistory::kRecent, ask), false);
  h->Late(5, f, 1); Is("late", h->Hidden(5, f, ask), true);
  gpu[1] = 0; ++f; Is("late, hidden meanwhile", h->Hidden(5, f, ask), true);
  h->Late(5, f, 2); gpu[2] = 1; ++f; Is("late, visible meanwhile", h->Hidden(5, f, ask), false);
  h->Answered(5, f, false, ask); ++f; Is("hidden once after that", h->Hidden(5, f, ask), false);
  hide(6, kSteady); h->Late(6, f, 3); ++f; Is("the late one is not there either", h->Hidden(6, f, ask), true);
  h->Late(6, f, 4); f += UmbraHistory::kRecent; Is("and never comes", h->Hidden(6, f, ask), false);
  hide(8, kSteady); h->Answered(8, f - 1, true, ask); Is("asked for twice, seen once", h->Hidden(8, f, ask), false);
  for (int i = 0; i < kSteady / 2; ++i) { h->Answered(9, f, false, ask); h->Answered(9, f, false, ask); ++f; }
  Is("asked for twice a frame counts once", h->Hidden(9, f, ask), false);
  hide(10, kSteady); Is("the camera turns round", h->Camera(7, near, back), true);
  Is("after it", h->Hidden(10, f, ask), false);
  hide(10, kSteady); Is("hidden from the new place", h->Hidden(10, f, ask), true);
  h->Late(10, f, 5); gpu[5] = 0; h->Camera(7, far, back); ++f;
  Is("a late answer from before the camera jumped", h->Hidden(10, f, ask), false);
  hide(11, kSteady); Is("another view", h->Camera(8, eye, ahead), true);
  Is("is another place", h->Hidden(11, f, ask), false);
  Is("back in the first", h->Camera(7, far, back), false);
  Is("its objects are known", h->Hidden(11, f, ask), true);
  const float nan[3] = {__builtin_nanf(""), 0, 0};
  Is("no number", h->Camera(7, nan, back), true);

  // A model: 3,000 objects behind walls, each comes into view for a while now and then; the GPU's answer is there in the same
  // frame, or a frame or two later. How many frames late is one seen, and how many hidden ones are drawn for nothing?
  std::mt19937 rnd(1);
  auto m = std::make_unique<UmbraHistory>();
  constexpr int kObjects = 3000, kFrames = 3000;
  std::vector<int> seen(kObjects, 0), missing(kObjects, 0);
  struct Answer { uint64_t frame; int value; };
  std::map<uint64_t, Answer> answers;
  uint64_t seq = 100;
  long late = 0, wasted = 0, wasted_before = 0, worst = 0, missed = 0, appeared = 0;
  for (uint64_t now = 1; now <= kFrames; ++now) {
    const auto there = [&](uint64_t s) { const auto it = answers.find(s); return it == answers.end() || it->second.frame > now ? -1 : it->second.value; };
    m->Camera(1, eye, ahead);
    for (int o = 0; o < kObjects; ++o) {
      if (seen[o] > 0) --seen[o];
      else if (rnd() % 400 == 0) seen[o] = 5 + rnd() % 40, ++appeared;
      const bool visible = seen[o] > 0;
      const uint64_t s = ++seq;
      const int delay = rnd() % 3 ? 0 : rnd() % 20 ? 1 : 2;
      answers[s] = {now + delay, visible};
      bool drawn;
      if (delay == 0) m->Answered(o * 4 + 1, now, visible, there), drawn = visible;
      else {
        ++late;
        const bool hidden = m->Hidden(o * 4 + 1, now, there);
        m->Late(o * 4 + 1, now, s);
        drawn = !hidden;
        wasted += drawn && !visible;
        wasted_before += !visible;
      }
      missing[o] = visible && !drawn ? missing[o] + 1 : 0;
      missed += visible && !drawn;
      worst = std::max<long>(worst, missing[o]);
    }
    while (!answers.empty() && answers.begin()->first + 5 * kObjects < seq) answers.erase(answers.begin());
  }
  std::printf("model: %ld late answers; hidden objects drawn for nothing %ld (all visible: %ld); %ld objects came into view, "
              "%ld frames without one, at most %ld in a row\n", late, wasted, wasted_before, appeared, missed, worst);
  if (worst > 2 || wasted * 4 > wasted_before) ++bad;
  std::printf(bad ? "%d wrong\n" : "all right\n", bad);
  return bad != 0;
}
