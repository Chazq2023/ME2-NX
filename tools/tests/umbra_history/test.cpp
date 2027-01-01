// The GPU's late answers to Umbra's questions (app/me2nx_src/me2nx_umbra_history.h):
// c++ -std=c++20 -I app/me2nx_src test.cpp
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <vector>
#include "me2nx_umbra_history.h"
using me2nx::UmbraHistory;
using me2nx::UmbraMemory;
using Now = UmbraHistory::Now;
using Question = UmbraHistory::Question;
int bad = 0;
void Is(const char* what, long got, long want) {
  if (got != want) { ++bad; std::printf("WRONG %s: %ld, not %ld\n", what, got, want); }
}
constexpr uint32_t kCamera = 0x1000, kOther = 0x1800, kObjects = 0x10000, kPlaces = 0x80000, kBits = 0xC0000, kParents = 0xD0000;
std::vector<uint8_t> ram(1 << 20);
UmbraMemory Memory() { return {ram.data(), kCamera, kParents}; }
void Clear(uint32_t objects, uint32_t places) {
  std::fill(ram.begin(), ram.end(), uint8_t(0));
  const UmbraMemory m = Memory();
  m.Store(kCamera + 764, objects), m.Store(kCamera + 768, kObjects), m.Store(kCamera + 776, places);
  m.Store(kCamera + 780, kPlaces), m.Store(kCamera + 792, kBits);
  for (uint32_t i = 0; i < places; ++i) m.Store(kParents + i * 24 + 12, i ? ((i - 1) / 2) << 2 | 1 : 0xFFFFFFFCu);
}
Question Ask(std::initializer_list<uint32_t> numbers, bool node = false) {
  Question q;
  q.camera = kCamera;
  for (uint32_t n : numbers) q.object[q.count++] = {0x40000000u + n * 64 + (node ? 0x1000000u : 0), n, node};
  return q;
}
uint32_t Id(uint32_t n) { return Ask({n}).object[0].id; }

void Rules() {
  constexpr int kSteady = UmbraHistory::kSteady;
  std::map<uint64_t, int> gpu;
  const auto ask = [&](uint64_t seq) { const auto it = gpu.find(seq); return it == gpu.end() ? -1 : it->second; };
  const float eye[3] = {100, 200, 300}, near[3] = {110, 200, 300}, far[3] = {900, 200, 300};
  const float ahead[3] = {1, 0, 0}, back[3] = {-1, 0, 0};
  auto h = std::make_unique<UmbraHistory>();
  uint64_t f = 1000, seq = 0;
  std::map<uint32_t, int> told;
  const auto resolve = [&](uint32_t camera = kCamera) { told.clear(); h->Resolve(camera, f, ask, [&](const UmbraHistory::Object& o, Now n) { told[o.number] = int(n); }); };
  const auto hide = [&](const Question& q, int n) { for (int i = 0; i < n; ++i) h->Late(q, f, ++seq), gpu[seq] = 0, ++f, resolve(); };
  Is("the first camera", h->Camera(7, eye, ahead), true);
  Is("the camera moves a little", h->Camera(7, near, ahead), false);
  Is("never asked for", h->Hidden(Id(5), f), false);
  hide(Ask({5}), 1); Is("hidden once", told[5], int(Now::kHidden)); Is("is not hidden yet", h->Hidden(Id(5), f), false);
  hide(Ask({5}), kSteady - 1); Is("hidden for long", told[5], int(Now::kSteadyHidden)); Is("is", h->Hidden(Id(5), f), true);
  h->Late(Ask({5}), f, ++seq); h->Late(Ask({5}), f, seq); gpu[seq] = 0; resolve(); Is("an answer of this frame waits", told.size(), 0);
  ++f; resolve(kOther); Is("another camera's too", told.size(), 0); resolve(); Is("is told once", told.size(), 1); resolve(); Is("and not again", told.size(), 0);
  h->Late(Ask({5}), f, ++seq); ++f; resolve(); Is("not there yet", told.size(), 0); Is("still hidden", h->Hidden(Id(5), f), true);
  gpu[seq] = 1; ++f; resolve(); Is("there two frames later", told[5], int(Now::kVisible)); Is("no longer hidden", h->Hidden(Id(5), f), false);
  hide(Ask({6}), kSteady); f += UmbraHistory::kRecent; Is("not asked for in a while", h->Hidden(Id(6), f), false);
  hide(Ask({6}), 1); Is("hidden again after that", told[6], int(Now::kHidden));
  h->Late(Ask({6}), f, ++seq); f += UmbraHistory::kRecent + 1; resolve(); gpu[seq] = 0; resolve(); Is("an answer that never came", told.size(), 0);
  hide(Ask({1, 2, 3}), kSteady); Is("a group", told.size(), 3); Is("is hidden", h->Hidden(Id(2), f), true);
  h->Late(Ask({1, 2, 3}), f, ++seq); gpu[seq] = 1; ++f; resolve(); Is("a visible group", told[2], int(Now::kAlone)); Is("its objects are drawn", h->Hidden(Id(2), f), false);
  for (uint32_t n : {1, 2, 3}) h->Late(Ask({n}), f, ++seq), gpu[seq] = n == 3;
  ++f; resolve();
  Is("one of them was it", told[3], int(Now::kVisible)); Is("the others were not", told[1], int(Now::kSteadyHidden)); Is("and are hidden again", h->Hidden(Id(2), f), true);
  // The same when the group and its objects are asked about in one frame.
  hide(Ask({21, 22}), kSteady);
  h->Late(Ask({21, 22}), f, ++seq); gpu[seq] = 1; h->Late(Ask({21}), f, ++seq); gpu[seq] = 0; h->Late(Ask({22}), f, ++seq); gpu[seq] = 1;
  ++f; resolve(); Is("in one frame, hidden", told[21], int(Now::kSteadyHidden)); Is("in one frame, visible", told[22], int(Now::kVisible));
  h->Late(Ask({1}), f, ++seq); gpu[seq] = 0; h->Answered(Ask({1}), f, seq, true); ++f; resolve(); Is("late at first, then in time", told.size(), 0); Is("counts", h->Hidden(Id(1), f), false);
  hide(Ask({10}), kSteady); Is("the camera turns round", h->Camera(7, near, back), true);
  Is("after it", h->Hidden(Id(10), f), false);
  hide(Ask({10}), kSteady); Is("hidden from the new place", h->Hidden(Id(10), f), true);
  h->Late(Ask({10}), f, ++seq); gpu[seq] = 0; h->Camera(7, far, back); ++f; resolve();
  Is("a late answer from before the camera jumped", told[10], int(Now::kHidden)); Is("is not enough", h->Hidden(Id(10), f), false);
  const float nan[3] = {__builtin_nanf(""), 0, 0};
  Is("no number", h->Camera(7, nan, back), true);

  Clear(40, 40);
  const UmbraMemory m = Memory();
  const auto object = [&](uint32_t n) { return ram[kObjects + n * 8] * 256 + ram[kObjects + n * 8 + 1]; };
  const auto place = [&](uint32_t n) { return (m.Load(kPlaces + n * 12 + 8) >> 22 & 0xFF) * 2 + (m.Load(kBits + n / 32 * 4) >> (n % 32) & 1); };
  const auto o = [&](uint32_t n, bool node, Now now) { return m.Write(Ask({n}, node).object[0], now); };
  ram[kObjects + 7 * 8 + 1] = 200;
  o(7, false, Now::kHidden); Is("object: hidden once", object(7), 0x100);
  o(7, false, Now::kSteadyHidden); Is("object: hidden for long", object(7), 0x200);
  ram[kObjects + 7 * 8] = 90; o(7, false, Now::kSteadyHidden); Is("object: and longer", object(7), 90 * 256);
  o(7, false, Now::kAlone); Is("object: alone", object(7), 0x100);
  o(7, false, Now::kVisible); Is("object: visible", object(7), 1);
  Is("object: the next one", object(8), 0); Is("object: gone", o(40, false, Now::kVisible), false);
  m.Store(kPlaces + 38 * 12 + 8, 0xC03FFFFF | 9u << 22);
  o(38, true, Now::kVisible);
  for (uint32_t n : {18, 8, 3, 1, 0}) Is("place: what it is in is visible", place(n), 1);
  Is("place: visible", place(38), 1); Is("place: its other bits", m.Load(kPlaces + 38 * 12 + 8), 0xC03FFFFF); Is("place: not its neighbour", place(37), 0);
  o(38, true, Now::kHidden); Is("place: hidden once", place(38), 0); o(38, true, Now::kSteadyHidden); Is("place: hidden for long", place(38), 2);
  Is("place: what it is in stays", place(18), 1); Is("place: gone", o(40, true, Now::kHidden), false);
}

// Umbra's own rules (sub_82DE57E8, sub_82DE59D8, sub_82DE7198), with every answer late: some objects behind walls, each comes
// into view now and then. How many hidden ones are drawn for nothing, and how many frames late is one that is seen?
struct Result { double drawn, hidden_drawn, questions; long worst, missed, appeared; };
Result Model(bool history, int kCount, int come, int late2) {
  constexpr int kFrames = 1500;
  Clear(uint32_t(kCount), 0);
  const UmbraMemory m = Memory();
  std::mt19937 rnd(1);
  auto h = std::make_unique<UmbraHistory>();
  const float eye[3] = {0, 0, 0}, ahead[3] = {1, 0, 0};
  std::vector<int> seen(kCount), missing(kCount), asked(kCount);
  for (int i = 0; i < kCount; i += 3) seen[i] = 1 << 30;  // a third is always in view
  struct Answer { uint64_t frame; int value; };
  std::map<uint64_t, Answer> answers;
  uint64_t seq = 0;
  Result r{};
  for (uint64_t now = 1; now <= kFrames; ++now) {
    for (int o = 0; o < kCount; ++o)
      if (seen[o] > 0) --seen[o];
      else if (int(rnd() % 100000) < come) seen[o] = 10 + rnd() % 60, ++r.appeared;
    std::vector<char> drawn(kCount);
    h->Camera(1, eye, ahead);
    if (history)
      h->Resolve(kCamera, now, [&](uint64_t s) { const auto it = answers.find(s); return it == answers.end() || it->second.frame > now ? -1 : it->second.value; },
                 [&](const UmbraHistory::Object& o, Now n) { m.Write(o, n); });
    const auto set = [&](uint32_t o, bool visible) {  // sub_82DE1DD0
      uint8_t* e = &ram[kObjects + o * 8];
      e[visible ? 0 : 1] = 0;
      if (e[visible ? 1 : 0] < 255) ++e[visible ? 1 : 0];
      asked[o] = int(now);
      if (visible) drawn[o] = 1;
    };
    const auto question = [&](const Question& q) {  // the answer: late; true = visible
      bool any = false, hidden = history;
      for (uint32_t i = 0; i < q.count; ++i) any |= seen[q.object[i].number] > 0;
      answers[++seq] = {now + (int(rnd() % 100) < late2 ? 2 : 1), any};
      ++r.questions;
      if (!history) return true;
      h->Late(q, now, seq);
      for (uint32_t i = 0; hidden && i < q.count; ++i) hidden = h->Hidden(q.object[i].id, now);
      return !hidden;
    };
    std::vector<uint32_t> visible, group;
    const auto ask_group = [&] {
      if (group.empty()) return;
      Question q;
      q.camera = kCamera;
      for (uint32_t o : group) q.object[q.count++] = Ask({o}).object[0];
      const bool v = question(q);
      for (uint32_t o : group) if (!v) set(o, false); else set(o, question(Ask({o})));
      group.clear();
    };
    for (uint32_t o = 0; o < uint32_t(kCount); ++o) {
      const int times = ram[kObjects + o * 8];
      if (!times) { visible.push_back(o), drawn[o] = 1; continue; }
      if (times == 1) { set(o, question(Ask({o}))); continue; }
      group.push_back(o);
      if (group.size() == 10) ask_group();
    }
    ask_group();
    std::stable_sort(visible.begin(), visible.end(), [&](uint32_t a, uint32_t b) { return asked[a] < asked[b]; });
    for (size_t i = 0; i < std::min(visible.size(), visible.size() / 9 + 1); ++i) set(visible[i], question(Ask({visible[i]})));
    for (int o = 0; o < kCount; ++o) {
      r.drawn += drawn[o];
      r.hidden_drawn += drawn[o] && seen[o] <= 0;
      missing[o] = seen[o] > 0 && !drawn[o] ? missing[o] + 1 : 0;
      r.missed += missing[o] > 0;
      r.worst = std::max<long>(r.worst, missing[o]);
    }
    while (!answers.empty() && answers.begin()->first + 10000 < seq) answers.erase(answers.begin());
  }
  r.drawn /= kFrames, r.hidden_drawn /= kFrames, r.questions /= kFrames;
  return r;
}

int main() {
  Rules();
  for (const auto& [name, count, come, late2] : {std::tuple{"the camera stands", 360, 20, 2}, {"the camera moves", 360, 400, 2}, {"the GPU is late", 360, 100, 30}}) {
    const Result a = Model(false, count, come, late2), b = Model(true, count, come, late2);
    std::printf("%-18s %d objects: without, %.0f drawn of them %.0f hidden, %.0f questions; with, %.0f drawn of them %.0f hidden, %.0f questions; "
                "%ld came into view, late by %ld frames in all, at most %ld\n", name, count, a.drawn, a.hidden_drawn, a.questions, b.drawn, b.hidden_drawn, b.questions,
                b.appeared, b.missed, b.worst);
    Is("without the answers everything is drawn", long(a.hidden_drawn) > 100, 1);
    Is("most of what is hidden is not drawn", b.hidden_drawn * (come > 200 ? 3 : 5) < a.hidden_drawn, 1);
    Is("at most two frames late", b.worst <= 2, 1);
  }
  std::printf(bad ? "%d wrong\n" : "all right\n", bad);
  return bad != 0;
}
