// Whose pose may wait (app/me2nx_src/me2nx_pose_rate.h): c++ -std=c++20 -I app/me2nx_src test.cpp
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "me2nx_pose_rate.h"

// Objects, classes and names as the game has them: class + 52, the class it derives from + 60, name + 44.
struct Fake {
  std::map<uint32_t, uint32_t>* words;
  uint32_t u32(uint32_t va) const { const auto i = words->find(va); return i == words->end() ? 0 : i->second; }
  uint16_t u16(uint32_t va) const { const uint32_t w = u32(va & ~3u); return uint16_t(va & 2 ? w : w >> 16); }
};

int main() {
  int bad = 0;
  const auto must = [&](bool ok, const char* what) { if (!ok) ++bad, std::printf("WRONG: %s\n", what); };
  constexpr float kFrame = 1.0f / 30.0f;

  // 90 actors of one to four skeletons, now in sight, now out of it, a few of them moved by their animation for a while: all skeletons of an actor take their poses in the same frames, the time they are given is the time that passed,
  // and the work is even.
  const auto rate = std::make_unique<me2nx::PoseRate>();
  std::mt19937 rng(1);
  struct Skeleton { uint32_t at; double given = 0, passed = 0; int since = 0; };
  struct One { uint32_t at; std::vector<Skeleton> all; uint32_t every = 3; bool tied = false; int worst = 0; };
  std::vector<One> actors(90);
  for (One& a : actors) {
    a.at = 0xA0000000u + uint32_t(rng() % 0x400000) * 16;
    for (int n = 1 + int(rng() % 4); n; --n) a.all.push_back({0xA8000000u + uint32_t(rng() % 0x400000) * 16});
  }
  double uneven = 0;
  long waits = 0, ticks = 0, apart = 0, tied_waits = 0;
  for (int frame = 0; frame < 6000; ++frame) {
    rate->NextTick();
    int poses = 0;
    double share = 0;  // what they come to with the work spread evenly
    for (One& a : actors) {
      if (rng() % 200 == 0) a.every = 1 + rng() % 3;
      if (rng() % 400 == 0) a.tied = !a.tied;
      int took = 0;
      for (size_t i = 0; i < a.all.size(); ++i) {
        Skeleton& s = a.all[i];
        const bool tied = a.tied && i == 0;  // the body
        s.passed += kFrame, ++ticks;
        me2nx::PoseRate::Actor* const x = rate->Of(a.at, [&](const me2nx::PoseRate::Actor&) { return a.every; });
        if (x) x->tied_now |= tied;
        if (x && !tied && rate->Waits(*x) && rate->Owe(s.at, kFrame)) {
          ++waits, a.worst = std::max(a.worst, ++s.since);
          continue;
        }
        s.given += kFrame + rate->Behind(s.at);
        s.since = 0, ++poses, ++took;
      }
      apart += took != 0 && took != int(a.all.size());
      tied_waits += a.tied && took == 0;
      share += double(a.all.size()) / (a.tied ? 1 : a.every);
    }
    if (frame > 20) uneven = std::max(uneven, std::fabs(poses - share));
  }
  double error = 0;
  int worst = 0;
  for (const One& a : actors) {
    worst = std::max(worst, a.worst);
    for (const Skeleton& s : a.all) error = std::max(error, std::fabs(s.given + s.since * kFrame - s.passed));
  }
  std::printf("90 actors, 6000 frames: %.0f %% of the poses waited, at most %.0f more or less in a frame than an even share, at "
              "most %d frames behind, %ld times a part of an actor alone (just tied), time off by %.4f s\n",
              100.0 * waits / ticks, uneven, worst, apart, error);
  must(worst <= 3, "a pose waits two frames at most, three where the rate changes");
  must(error < 0.02, "time is lost or given twice");
  must(waits > ticks / 7 && uneven < 40, "the work is not spread");
  must(apart < 700 && tied_waits == 0, "a head and its body take turns");  // the frame in which the body becomes tied

  // The first tick of an actor is a pose. After a while without a word it is new again.
  me2nx::PoseRate one;
  const auto three = [](const me2nx::PoseRate::Actor&) { return 3u; };
  one.NextTick();
  me2nx::PoseRate::Actor* a = one.Of(0xA1000000u, three);
  must(a && !one.Waits(*a), "the first tick is not a pose");
  one.NextTick();
  must(one.Of(0xA1000000u, three) && a->every == 3, "the second tick is not the rule's");
  must(one.Owe(0xA1000040u, 1.0f), "no room");
  for (int i = 0; i < 20; ++i) one.NextTick();
  must(one.Behind(0xA1000040u) == 0.0f, "an old debt is paid to a new object");
  must(one.Behind(0xA2000000u) == 0.0f, "a debt nobody has");
  must(!one.Waits(*one.Of(0xA1000000u, three)), "back after a while: not a pose");

  // Who may wait: characters, vehicles, placed objects, doors; a stage has a rule of its own. Not what carries a camera, nor a class whose name only begins so.
  std::map<uint32_t, uint32_t> words;
  const Fake memory{&words};
  words[0x82EC2608u] = 0x1000;
  uint32_t names = 0;
  const auto name = [&](const std::string& text) {
    const uint32_t entry = 0x10000 + 0x100 * ++names;
    for (uint32_t i = 0; i < text.size(); ++i) words[(entry + 16 + 2 * i) & ~3u] |= uint32_t(text[i]) << (i & 1 ? 0 : 16);
    words[0x1000 + 4 * names] = entry;
    return names;
  };
  std::map<std::string, uint32_t> classes;
  const auto type = [&](const char* text, const char* from) {
    const uint32_t at = classes[text] = 0x40000 + 0x100 * uint32_t(classes.size());
    words[at + 44] = name(text), words[at + 60] = from ? classes.at(from) : 0;
  };
  type("Object", nullptr), type("Actor", "Object"), type("Pawn", "Actor"), type("BioPawn", "Pawn"), type("Vehicle", "Pawn");
  type("BioArtPlaceable", "Actor"), type("BioInert", "BioArtPlaceable"), type("BioUseable", "BioArtPlaceable");
  type("BioDoor", "BioArtPlaceable"), type("BioStageCamera", "Actor");
  type("BioStage", "Actor"), type("SkeletalMeshActor", "Actor"), type("CameraActor", "Actor"), type("PawnCamera", "Actor");
  me2nx::MayWait<Fake> may;
  for (int again = 0; again < 2; ++again)
    for (const auto& [text, at] : classes) {
      const bool ordinary = text == "Pawn" || text == "BioPawn" || text == "Vehicle" || text == "BioArtPlaceable" ||
                            text == "BioInert" || text == "BioUseable" || text == "BioDoor";
      const me2nx::Waits right = ordinary ? me2nx::Waits::kOrdinary : text == "BioStage" ? me2nx::Waits::kStage : me2nx::Waits::kNever;
      words[0x90000 + 52] = at;
      must(may(memory, 0x90000) == right, ("who may wait: " + text).c_str());
    }
  words[classes["BioPawn"] + 44] = words[classes["CameraActor"] + 44];  // the class is gone, another one is at its address
  words[classes["BioPawn"] + 60] = classes["Actor"], words[0x90000 + 52] = classes["BioPawn"];
  must(may(memory, 0x90000) == me2nx::Waits::kNever, "an old answer for a new class");
  words[0x90000 + 52] = 0;
  must(may(memory, 0x90000) == me2nx::Waits::kNever, "an actor without a class");
  std::puts(bad ? "pose rate: WRONG" : "pose rate: ok");
  return bad != 0;
}
