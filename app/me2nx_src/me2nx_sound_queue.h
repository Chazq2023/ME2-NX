// The sound voices that play a stream, and how much each still has (me2nx_sound_queue.cpp; tools/tests/sound_queue).
//
// From DAO-NX (app/me2_src/me2_audio_gate.cpp).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace me2nx::sound {

class Streams {
 public:
  static constexpr int64_t kPlaysNs = 250'000'000;  // since its last block: after that the stream has ended
  static constexpr uint32_t kBlocks = 3;            // from so many blocks on it is a stream and not one sound
  static constexpr int kMost = 64;                  // more blocks than that is not a count

  // The thread that gives a voice a block.
  void Given(uint32_t voice, int64_t now) {
    Voice* free = nullptr;
    Voice* oldest = &voices_[0];
    for (Voice& v : voices_) {
      const uint32_t at = v.at.load(std::memory_order_relaxed);
      if (at == voice) {
        v.last.store(now, std::memory_order_relaxed);
        v.blocks.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      if (!at && !free) free = &v;
      if (v.last.load(std::memory_order_relaxed) < oldest->last.load(std::memory_order_relaxed)) oldest = &v;
    }
    Voice& v = free ? *free : *oldest;
    v.at.store(0, std::memory_order_relaxed);
    v.blocks.store(1, std::memory_order_relaxed);
    v.last.store(now, std::memory_order_relaxed);
    v.at.store(voice, std::memory_order_release);
  }

  // The voice is about to go.
  void Gone(uint32_t voice) {
    for (Voice& v : voices_)
      if (v.at.load(std::memory_order_relaxed) == voice) v.at.store(0, std::memory_order_release);
  }

  // The blocks of the stream that has the fewest, -1 without a stream. left(voice): what the voice has.
  template <class Left>
  int Fewest(int64_t now, Left left) const {
    int fewest = -1;
    for (const Voice& v : voices_) {
      const uint32_t at = v.at.load(std::memory_order_acquire);
      if (!at || v.blocks.load(std::memory_order_relaxed) < kBlocks || now - v.last.load(std::memory_order_relaxed) >= kPlaysNs)
        continue;
      const uint32_t has = left(at);
      const int n = has > uint32_t(kMost) ? kMost : int(has);
      if (fewest < 0 || n < fewest) fewest = n;
    }
    return fewest;
  }

 private:
  struct Voice {
    std::atomic<uint32_t> at{0};  // its address in the game's memory, 0: none
    std::atomic<uint32_t> blocks{0};
    std::atomic<int64_t> last{0};
  };
  std::array<Voice, 16> voices_;
};

}  // namespace me2nx::sound
