// ME1-NX (2026-12-31): how much of a lamp was visible, for its lens flare, when the GPU's answer is late.
//
// For culling, an occlusion query without an answer counts as "visible": it can only cost a draw. A lens flare
// (sub_82864CF8, sub_828F1B80; ME1: sub_82714FA8, sub_82714120) takes the count itself: brightness = pixels / (screen * 1 % of its size), at most 1. There
// "visible" is a flare at full strength: in the Citadel, whose frames are longer than 33 ms on the GPU, blue streaks
// flashed over the walls whenever an answer was late. So a flare keeps the last count the GPU gave for it, and one that
// never had a count, or not for a while, starts dark: its answer is there a frame later.
#pragma once

#include <cstdint>
#include <unordered_map>

namespace me2nx {

class FlareCounts {
 public:
  // The count for the light 'light' of the view 'view' in the game's frame 'frame': 'count' when the GPU measured it.
  uint32_t Take(uint32_t view, uint32_t light, bool measured, uint32_t count, uint64_t frame) {
    const uint64_t key = uint64_t(view) << 32 | light;
    if (measured) {
      if (last_.size() >= kMost) last_.clear();  // lights of levels long gone
      last_[key] = {count, frame};
      return count;
    }
    const auto it = last_.find(key);
    return it != last_.end() && frame - it->second.frame <= kKept ? it->second.count : 0;
  }

 private:
  struct Last {
    uint32_t count;
    uint64_t frame;
  };
  static constexpr size_t kMost = 4096;
  static constexpr uint64_t kKept = 15;  // frames: half a second
  std::unordered_map<uint64_t, Last> last_;
};

}  // namespace me2nx
