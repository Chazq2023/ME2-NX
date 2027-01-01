// ME2-NX (2027-01-01): which checks of a one-byte texture (k_8) read all of it.
//
// A texture in the game's memory is checked once in each frame it is used in: has the game written it since it was given to the
// GPU? For most a few lines of it are read. One-byte textures were read whole, always (DAO-NX, 2026-12-28): Dragon Age keeps
// its letters in one, and a new letter falls between the lines. Mass Effect 2 keeps the shadows of its levels' lamps in
// such textures: in the shuttle bay 14 MB of them a frame, 3.4 ms of the renderer's thread, and through the cache that all
// four cores share, seven times its size, so that every other thread found its own data gone (run 21). In all logs
// one single texture of the kind ever changed, of 32 KB.
//
// Now: small ones are still read whole. A larger one is, until 60 checks in a row found it the same; then its lines are
// enough, and all of it is read every second or two, and for a while after the game had it locked for writing. Once
// it is seen to change, the 60 begin again: what letters are added to is read whole as long as there are new ones.
//
// Kept free of the renderer's headers: tools/tests/still_texture tests it.
#pragma once
#include <cstdint>

namespace renut::gpu {

class StillTexture {
 public:
  static constexpr uint32_t kSmallBytes = 64u << 10, kChecks = 60, kEvery = 45, kUnlockFrames = 8;

  // Whether its lines are enough in this frame, provided they hash as Lines() says. `name`: any number of the texture's, so
  // that those of a level, all used first in the same frame, are not read whole in the same one again. `unlocked`: the last
  // frame the game unlocked it in, 0 for never.
  bool LinesEnough(uint64_t frame, uint32_t bytes, uint32_t name, uint64_t unlocked) const {
    return same_ >= kChecks && bytes > kSmallBytes && frame - whole_ < kEvery + ((name * 2654435761u) >> 27) &&
           (!unlocked || whole_ >= unlocked + kUnlockFrames);
  }
  uint64_t Lines() const { return lines_; }

  // It was read whole. True: give Lines(hash of its lines) next, of the bytes just read.
  bool Whole(uint64_t frame, bool same) {
    whole_ = frame;
    if (!same) return same_ = 0, false;
    return same_ < kChecks && ++same_ == kChecks;
  }
  void Lines(uint64_t hash) { lines_ = hash; }

 private:
  uint64_t whole_ = 0, lines_ = 0;
  uint32_t same_ = 0;
};

}  // namespace renut::gpu
