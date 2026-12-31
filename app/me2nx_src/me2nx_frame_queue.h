// ME1-NX (2026-12-31): one finished frame kept in hand, so that a frame of the game that takes too long is not seen.
//
// The game holds 30 frames a second on average in the Citadel, but not every frame takes 33 ms: a garbage collection, a
// slice of loading or a crowd coming into view makes one of 36 to 48, and the next ones are shorter (run 23: 30 to 47 of
// 300 frames over 34 ms, 29.7 to 29.9 fps). The limiter released each frame on a timer of its own and the screen took an
// image as soon as it was there, so every late one was shown for three refreshes instead of two.
//
// Now each image has a place on the screen: two refreshes after the one before it (the swap chain's interval is 2, so the
// display itself keeps an early image back). The game may go on two and a half refreshes, 42 ms, before its frame's place.
// The GPU needs some 27 of them; the rest is what a late frame can use up before anyone sees it, and the shorter ones after
// it earn it back. In the model (tools/tests/frame_queue) the images that do not get their two refreshes go from 14 % to
// 0.4 % in the Citadel, and from 19 % to 3 % in its busiest seconds. The price is 7 to 15 ms more between the controller
// and the picture; half a refresh less or more in hand changes little (0.6 % and 0.2 %).
//
// This class only counts: which image is on the screen, since when, and how many are on their way. No clock and no thread
// of its own, so tools/tests/frame_queue runs it against a model of the game, the GPU and the screen.
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <utility>

namespace me2nx {

class FrameQueue {
 public:
  static constexpr uint32_t kInterval = 2;     // refreshes an image stays, at least
  static constexpr uint32_t kImages = 3;       // the swap chain's
  static constexpr uint32_t kLeadHalves = 5;   // half refreshes between the game's Swap and its image's place
  static constexpr uint64_t kStaleNs = 100'000'000;  // no refresh for this long: the screen is asleep, or its event lost

  struct Stats {
    uint32_t on_time = 0, late1 = 0, late2 = 0, longer = 0;  // images shown for 2, 3, 4 and more refreshes
    uint32_t corrected = 0;                                  // the count was behind what the display must have shown
    uint32_t waited = 0, at_once = 0;                        // the game's frames: held for their time; already late
    uint32_t longest = 0;                                    // refreshes
  };

  void SetLead(uint32_t half_refreshes) { lead_halves_ = half_refreshes; }  // before anything else

  // The display's thread, at each refresh. done(index): whether the GPU has finished that image.
  template <class Done>
  void Refresh(uint64_t now, uint64_t period, Done&& done) {
    uint64_t next;
    {
      std::lock_guard lock(mutex_);
      period_ = period;
      refresh_ = now;
      if (shown_ == queued_) return;
      if (shown_at_ && now - shown_at_ < kInterval * period - period / 2) return;
      next = shown_ + 1;
    }
    if (!done(next)) return;  // asks the system: not with the lock
    std::lock_guard lock(mutex_);
    if (next != shown_ + 1) return;  // Queued() corrected the count meanwhile
    Show(next, now);
  }

  // The renderer: image `index` (one more than the last) went to the display; `blocked`: it had to wait for a free one.
  void Queued(uint64_t index, bool blocked) {
    std::lock_guard lock(mutex_);
    queued_ = index;
    // It was drawn into one of three. So the image three before it has left the screen, and the one after that has come;
    // if that one was only just taken off (`blocked`), it came at the last refresh.
    const uint64_t least = queued_ >= kImages - 1 ? queued_ - (kImages - 1) : 0;
    if (refresh_ && (shown_ < least || (blocked && shown_ == least + 1))) {
      ++stats_.corrected;
      shown_ = least;
      shown_at_ = refresh_;
    }
  }

  // The renderer is through with one of the game's frames (it may have shown nothing).
  void FrameEnded() {
    std::lock_guard lock(mutex_);
    ++ended_;
  }

  // The game's Swap, each of them, before the renderer gets the frame.
  void Swapped() {
    std::lock_guard lock(mutex_);
    ++swaps_;
    ended_ = std::min(ended_, swaps_ - 1);
  }

  // Then: `now`, when the game may go on. 0: the screen is not known, pace it otherwise.
  uint64_t Release(uint64_t now) {
    std::lock_guard lock(mutex_);
    if (!shown_ || !period_ || now > refresh_ + kStaleNs) return 0;
    const uint64_t ahead = (queued_ - shown_) + (swaps_ - ended_);  // images from the one on the screen to this frame's
    const uint64_t place = shown_at_ + ahead * kInterval * period_;
    const uint64_t lead = lead_halves_ * period_ / 2;
    uint64_t release = place > lead ? place - lead : 0;
    if (release <= now) {
      ++stats_.at_once;
      return now;
    }
    ++stats_.waited;
    return std::min(release, now + kInterval * period_ + period_ / 2);  // a wrong count must not hold the game
  }

  // What was shown since the last call.
  Stats Take() {
    std::lock_guard lock(mutex_);
    const Stats s = stats_;
    stats_ = Stats{};
    return s;
  }

  // The image on the screen, and since when.
  std::pair<uint64_t, uint64_t> OnScreen() {
    std::lock_guard lock(mutex_);
    return {shown_, shown_at_};
  }

 private:
  void Show(uint64_t index, uint64_t now) {
    if (shown_at_) {
      const uint32_t held = uint32_t((now - shown_at_ + period_ / 2) / period_);
      ++(held <= kInterval ? stats_.on_time : held == kInterval + 1 ? stats_.late1 : held == kInterval + 2 ? stats_.late2 : stats_.longer);
      stats_.longest = std::max(stats_.longest, held);
    }
    shown_ = index;
    shown_at_ = now;
  }

  std::mutex mutex_;
  uint32_t lead_halves_ = kLeadHalves;
  uint64_t period_ = 0, refresh_ = 0;       // the display's refresh, and its last one (ns)
  uint64_t queued_ = 0;                     // images given to the display
  uint64_t shown_ = 0, shown_at_ = 0;       // the one on the screen, and since when
  uint64_t swaps_ = 0, ended_ = 0;          // the game's frames: begun to be shown, through the renderer
  Stats stats_;
};

}  // namespace me2nx
