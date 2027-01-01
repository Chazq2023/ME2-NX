// ME1-NX (2026-12-30): where the time of a frame of the game's own thread goes, and how much of the frame is left.
//
// One pass of the engine's loop (FEngineLoop::Tick, sub_828559E0) is a frame of that thread. It must end within 33.3 ms
// for 30 fps. Two parts of it can take less today and the rest tomorrow, and the game gives each a fixed time, whatever
// else the frame has to do: loading the next areas (5 ms, 3 more while a map is prepared, 20 more when that is urgent)
// and deleting what the last garbage collection found (2 ms). Left() is what the others leave them (me2nx_tick.cpp).
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace me2nx::tick {

enum Part : int {
  kEngine,     // what no other part is
  kWorld,      // the world's tick but for the next two
  kActors,     // its actors, by groups
  kScripts,    // the levels' own scripts (Kismet)
  kStreaming,  // levels becoming visible or going
  kLoading,    // the packages being loaded, a slice a frame
  kBlocking,   // the same without a limit: the game waits for a package
  kPurge,      // objects deleted after a collection
  kGc,         // the collection
  kScreens,    // the views, the HUD, the menus
  kWait,       // for the rendering thread
  kParts
};

using Clock = std::chrono::steady_clock;

constexpr double kFrameMs = 1000.0 / 30.0;
constexpr double kMarginMs = 2.0;    // the frames are not all the same
constexpr double kUsualMost = 45.0;  // a pause (a menu that opens) says nothing about the frames after it

struct State {
  std::atomic<const void*> thread{nullptr};  // the context of the thread inside a tick, nullptr outside
  // That thread's own:
  Part part = kEngine;
  Clock::time_point since{};
  double ms[kParts] = {};
  uint32_t ticks = 0;           // since the start
  uint32_t deleted = 0;         // objects
  double loading_limit = 0.0;   // what the slices were given
  double usual = 0.0;           // what a tick takes without waiting, loading, collecting and deleting: up at once, down slowly
};
inline State g_state;

inline void Switch(Part to) {
  State& s = g_state;
  const auto now = Clock::now();
  s.ms[s.part] += std::chrono::duration<double, std::milli>(now - s.since).count();
  s.since = now;
  s.part = to;
}

inline bool Inside(const void* context) { return g_state.thread.load(std::memory_order_relaxed) == context; }

// The time until the end of the scope is `part`'s, but for the scopes inside it. Nothing on any other thread.
class Scope {
 public:
  Scope(const void* context, Part part) : inside_(Inside(context)), before_(g_state.part) {
    if (inside_) Switch(part);
  }
  ~Scope() {
    if (inside_) Switch(before_);
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  bool inside() const { return inside_; }

 private:
  const bool inside_;
  const Part before_;
};

// What this tick can still give to loading and deleting (ms; below 0: nothing). Only inside a tick.
inline double Left() {
  Switch(g_state.part);  // up to now
  const State& s = g_state;
  return kFrameMs - kMarginMs - s.usual - s.ms[kLoading] - s.ms[kBlocking] - s.ms[kPurge] - s.ms[kGc];
}

// `asked` ms, or as much of it as this tick has left, but at least `least`.
inline double Limit(double asked, double least) { return std::min(asked, std::max(Left(), least)); }

}  // namespace me2nx::tick
