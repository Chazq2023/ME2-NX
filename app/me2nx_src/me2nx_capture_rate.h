// ME2-NX (2027-01-01): pictures of the scene inside the scene (UE3's scene captures: the floor of the Illusive Man's room
// mirrors it), in every second frame while the frames take too long.
//
// For such a picture the engine goes through the whole scene once more: 14.5 of the 39 ms of the drawing thread in that room
// (run 6), and a frame has 33.3. UE3 has the means itself (a capture has its own frame rate, sub_824ED860 asks for it); the
// game asks for every frame. A mirror picture that is one frame old is hard to see, a frame that is late is not.
//
// Only while it is needed: when the frames with a capture in them take longer than kSlow on average, and until they take less
// than kFast. Never for a capture that was not drawn in the frame before, and never after the camera has jumped.
//
// One thread (UE3's rendering thread): no locks.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace me2nx {

class CaptureRate {
 public:
  static constexpr double kSlow = 31.5, kFast = 27.0;  // ms
  static constexpr int kCalm = 60;                     // frames with a capture in a row below kFast

  // The work of the frame that ends now.
  void Frame(double work_ms) {
    if (!captured_) return;
    captured_ = false;
    const double ms = work_ms < 45.0 ? work_ms : 45.0;  // one that loads something says little
    average_ += (ms - average_) / 8.0;
    if (average_ > kSlow) half_ = true;
    calm_ = average_ < kFast ? calm_ + 1 : 0;
    if (calm_ >= kCalm) half_ = false;
  }

  // Whether the capture can be left out in 'frame'; the place the scene is looked at from, and the direction (length 1).
  bool Skip(uint32_t capture, uint64_t frame, const float* eye, const float* forward) {
    Slot* s = &slots_[0];
    for (Slot& one : slots_) {
      if (one.capture == capture) { s = &one; break; }
      if (one.frame < s->frame) s = &one;
    }
    const float dx = eye[0] - s->eye[0], dy = eye[1] - s->eye[1], dz = eye[2] - s->eye[2];
    const float turn = forward[0] * s->forward[0] + forward[1] * s->forward[1] + forward[2] * s->forward[2];
    const bool still = s->capture == capture && dx * dx + dy * dy + dz * dz < 100.0f * 100.0f && turn > 0.98f;  // a NaN: no
    if (half_ && still && s->frame + 1 == frame) return true;
    *s = {capture, frame, {eye[0], eye[1], eye[2]}, {forward[0], forward[1], forward[2]}};
    captured_ = true;
    return false;
  }

  bool Half() const { return half_; }

 private:
  struct Slot {
    uint32_t capture = 0;
    uint64_t frame = 0;  // it was last drawn in
    float eye[3] = {}, forward[3] = {};
  };
  std::array<Slot, 8> slots_{};
  double average_ = 0.0;
  int calm_ = 0;
  bool half_ = false, captured_ = false;
};

}  // namespace me2nx
