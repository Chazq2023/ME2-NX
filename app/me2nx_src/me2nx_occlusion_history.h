// ME1-NX (2026-12-31): what the GPU last found about an object of the scene, for when its newest answer is late.
//
// The engine asks for every object in view, every frame, whether it can be seen, and reads the answer a frame later. When
// the GPU is behind, an answer that is not there was "visible": the frame then draws what is behind walls too, which makes
// the next answers later still. At the first view over the Citadel (run 25) that were ~250 objects a frame, of ~600.
//
// The queries themselves have no memory: the engine takes them from a pool, and asks for up to eight hidden objects with one,
// so the answer a query object gave before was another object's. Objects answered with it blinked (me2nx_occlusion_stale_hidden,
// off). So this remembers by object (its component), and an object is only taken as still hidden when the GPU found it hidden
// kSteady times in a row, up to the read before this one. One that comes into view then appears at most one frame late: that
// next read has the answer of this one.
//
// One thread reads the answers (UE3's rendering thread): no locks.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace me2nx {

class OcclusionHistory {
 public:
  enum class Known : uint8_t {
    kNothing,       // not asked for in the frame before, not known, or hidden only lately
    kVisible,       // visible in the frame before
    kSteadyHidden,  // hidden in the frame before, and in the kSteady - 1 before that
  };
  static constexpr uint16_t kSteady = 10;

  // In both, 'ask(seq)' is the GPU's answer to an earlier question: 1 visible, 0 hidden, -1 not there.

  // The GPU's answer for the question 'seq' about 'object', read in the game's frame 'frame'.
  template <class Ask>
  void Answered(uint32_t object, uint64_t frame, uint64_t seq, bool visible, Ask&& ask) {
    Entry& e = Find(object, frame);
    if (e.seq == seq && e.known) return;  // read again (two primitives of one component)
    if (e.frame != frame) {
      CatchUp(e, frame, ask);
      e.frame = frame;
    }
    e.seq = seq;
    Set(e, visible);
  }

  // The answer for 'seq' is late: what is known from before.
  template <class Ask>
  Known Late(uint32_t object, uint64_t frame, uint64_t seq, Ask&& ask) {
    Entry& e = Find(object, frame);
    if (e.frame == frame) return e.seq == seq ? e.before : Known::kNothing;  // read again, or new here
    e.before = !CatchUp(e, frame, ask) ? Known::kNothing
               : e.visible             ? Known::kVisible
               : e.hidden >= kSteady   ? Known::kSteadyHidden
                                       : Known::kNothing;
    e.frame = frame;
    e.seq = seq;
    e.known = false;
    return e.before;
  }

 private:
  struct Entry {
    uint32_t object = 0;
    uint16_t hidden = 0;  // answers "hidden" in a row
    bool known = false;   // the answer for seq
    bool visible = false;
    Known before = Known::kNothing;  // what Late said for seq
    uint64_t frame = 0;              // of the last read
    uint64_t seq = 0;                // its question
  };
  static constexpr size_t kSets = 2048, kWays = 4;  // 8192 objects

  // Before a read in a new frame: the last question's answer, if that was late, and whether there is one from the frame
  // before. Without it the count starts again.
  template <class Ask>
  static bool CatchUp(Entry& e, uint64_t frame, Ask&& ask) {
    if (e.frame + 1 == frame && !e.known && e.seq) {
      const int answer = ask(e.seq);
      if (answer >= 0) Set(e, answer != 0);
    }
    if (e.frame + 1 == frame && e.known) return true;
    e.hidden = 0;
    return false;
  }

  static void Set(Entry& e, bool visible) {
    e.known = true;
    e.visible = visible;
    e.hidden = visible ? 0 : e.hidden < UINT16_MAX ? uint16_t(e.hidden + 1) : e.hidden;
  }

  // The object's entry, or a new one in place of the one not read for the longest.
  Entry& Find(uint32_t object, uint64_t frame) {
    Entry* const set = &entries_[(((object >> 2) * 2654435761u) >> (32 - 11)) * kWays];
    Entry* oldest = set;
    for (size_t i = 0; i < kWays; ++i) {
      if (set[i].object == object) return set[i];
      if (set[i].frame < oldest->frame) oldest = &set[i];
    }
    *oldest = {};
    oldest->object = object;
    oldest->frame = frame;
    return *oldest;
  }

  std::array<Entry, kSets * kWays> entries_{};
};

}  // namespace me2nx
