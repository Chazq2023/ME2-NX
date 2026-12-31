// ME1-NX (2026-12-31): how often a character takes a new pose.
//
// The game's skeletal meshes have Unreal's bUpdateSkelWhenNotRendered on, all of them: bodies, heads, hair, weapons, of
// everyone in the levels that are loaded, get new bones every frame, seen or not, near or a few pixels high. On the
// Citadel that is a crowd: ~120 skeletons, 8 ms of every frame (run 24). me2nx_skeletons.cpp says how often whose pose is
// worth it; here is whose turn it is and how much time each is behind (its face and sounds go by the time a pose update is
// given).
//
// The turn is the actor's, not the skeleton's: a head hangs on the bones of its body, and with a turn of its own it would
// shake on the neck.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace me2nx {

// Which actors may go without a pose at all.
//   kOrdinary: characters and vehicles (Pawn), placed objects, doors and what else can be used (BioArtPlaceable).
//   kStage: a BioStage, the frame of a conversation. Its cameras are bones of its skeleton, and every camera of a
//     conversation is read from them (sub_82736CF8), so it needs its pose while the picture is taken from near it. The
//     cameras of the levels' 435 stages are 34 m from it at most, before an animation moves them.
//   kNever: everything else. The cameras of a cutscene hang on the bones of a skeleton nobody ever sees (423 of the levels'
//     CameraActors are attached to a bone of a SkeletalMeshActor, none to one of the above), and with its pose every
//     second frame the whole picture moves every second frame: run 27, the opening on the Normandy.
//
// `Memory` reads the game's: u32(address) and u16(address).
enum class Waits : uint8_t { kNever, kOrdinary, kStage };

template <class Memory>
class MayWait {
 public:
  Waits operator()(const Memory& m, uint32_t actor) {
    const uint32_t type = m.u32(actor + 52), name = m.u32(type + 44);
    for (const Known& k : known_)
      if (k.type == type && k.name == name) return k.may;
    Waits may = Waits::kNever;
    uint32_t depth = 0;
    for (uint32_t c = type; c && depth < 32 && may == Waits::kNever; c = m.u32(c + 60), ++depth) {  // + 60: its parent
      if (Is(m, c, "Pawn") || Is(m, c, "BioArtPlaceable")) may = Waits::kOrdinary;
      if (Is(m, c, "BioStage")) may = Waits::kStage;
    }
    if (known_.size() >= 64) known_.clear();
    known_.push_back({type, name, may});
    return may;
  }

 private:
  struct Known {
    uint32_t type, name;  // the name too: another class may come to the address
    Waits may;
  };
  static bool Is(const Memory& m, uint32_t object, std::string_view text) {
    const uint32_t names = m.u32(0x82EC2608u), entry = names ? m.u32(names + 4 * m.u32(object + 44)) : 0;
    if (!entry) return false;
    for (uint32_t i = 0; i < text.size(); ++i)
      if (m.u16(entry + 16 + 2 * i) != uint16_t(text[i])) return false;
    return m.u16(entry + 16 + 2 * uint32_t(text.size())) == 0;
  }
  std::vector<Known> known_;
};

class PoseRate {
 public:
  struct Actor {
    uint32_t actor = 0, tick = 0;
    uint32_t every = 1;                // this tick: a pose every so many
    bool unseen = false;               // the caller's
    bool tied = false, tied_now = false;  // one of them has to take every pose
  };

  void NextTick() { ++tick_; }
  uint32_t Tick() const { return tick_; }

  // The actor of a skeleton that ticks. At its first one in a tick `decide(actor)` says how often it takes a pose; nullptr
  // when there is no room for it: every pose then.
  template <class Decide>
  Actor* Of(uint32_t actor, Decide&& decide) {
    Actor* const place = Find(actors_, actor, &Actor::actor);
    if (!place) return nullptr;
    Actor& a = *place;
    if (a.actor != actor) {
      a = {};
      a.actor = actor;
      a.tied = true;  // until all of its skeletons have been seen once
    } else if (a.tick != tick_) {
      const bool known = tick_ - a.tick < kForgotten;
      a.tied = a.tied_now || !known;
    } else {
      return &a;
    }
    a.tick = tick_, a.tied_now = false;
    const uint32_t every = decide(a);  // asked for a tied one too: the caller counts who is in sight
    a.every = a.tied ? 1 : every;
    return &a;
  }

  // Whether the actor's skeletons go without a new pose this tick.
  bool Waits(const Actor& a) const { return a.every > 1 && (tick_ + (Hash(a.actor) >> 12)) % a.every != 0; }

  // `component` goes without one for a tick of `seconds`; false when there is no room to remember it: it must not then.
  bool Owe(uint32_t component, float seconds) {
    Debt* const d = Find(debts_, component, &Debt::component);
    if (!d) return false;
    if (d->component != component || tick_ - d->tick >= kForgotten) *d = {component, tick_, 0.0f};
    d->tick = tick_;
    d->seconds += seconds;
    return true;
  }

  // The time the pose of `component` is behind, now made up for.
  float Behind(uint32_t component) {
    Debt* const d = Find(debts_, component, &Debt::component);
    if (!d || d->component != component) return 0.0f;
    const float seconds = tick_ - d->tick < kForgotten ? d->seconds : 0.0f;
    d->seconds = 0.0f;
    return seconds;
  }

 private:
  static constexpr uint32_t kForgotten = 8;  // ticks without a word: gone, or another object at the address
  static constexpr uint32_t kActors = 1024, kDebts = 2048;

  struct Debt {
    uint32_t component = 0, tick = 0;
    float seconds = 0.0f;
  };

  static uint32_t Hash(uint32_t v) { return ((v >> 4) * 0x9E3779B1u) >> 8; }

  // Its entry, or the first of its places that is free or forgotten.
  template <class Table, class Key>
  typename Table::value_type* Find(Table& table, uint32_t object, Key key) {
    typename Table::value_type* room = nullptr;
    for (uint32_t i = 0; i < 4; ++i) {
      auto& e = table[(Hash(object) + i) & (table.size() - 1)];
      if (e.*key == object) return &e;
      if (!room && (e.*key == 0 || tick_ - e.tick >= kForgotten)) room = &e;
    }
    return room;
  }

  uint32_t tick_ = kForgotten;
  std::array<Actor, kActors> actors_{};
  std::array<Debt, kDebts> debts_{};
};

}  // namespace me2nx
