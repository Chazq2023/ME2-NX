// ME2-NX (2027-01-01): while the thread that draws cannot keep up, the depth pass leaves out more.
//
// In a wide fight that thread has 2,400 and more draws to make, and every other part of the console waits for it. The level
// says how far it is behind: 0 as long as a frame fits, towards 1 the longer the frames take. By it grows the size below which
// the depth pass leaves out an object (me2nx_depth_pass.cpp). That does not show: the colour pass writes the depth itself.
// Lamps were left out by it too, and that did show: me2nx_light_pass.cpp.
//
// Kept free of the game's headers: tools/tests/overload tests it.
#pragma once
#include <algorithm>
#include <cstdint>

namespace me2nx::overload {

// The level, from how long the thread that draws worked on each frame, or the renderer's thread behind it if that was longer
// (what they waited for others is no work).
class Level {
 public:
  static constexpr double kLate = 30.5, kEasy = 26.5;  // ms of a frame's 33.3
  void Frame(double work_ms) {
    // The middle one of three: a single long frame (something is loaded) is no overload.
    last_[next_] = work_ms, next_ = (next_ + 1) % 3;
    const double middle = std::max(std::min(last_[0], last_[1]), std::min(std::max(last_[0], last_[1]), last_[2]));
    if (middle > kLate) level_ = std::min(1.0, level_ + std::min(0.2, (middle - kLate) * 0.03));
    else if (middle < kEasy) level_ = std::max(0.0, level_ - 0.008);  // four seconds from the top: nothing comes and goes
  }
  float Get() const { return float(level_); }

 private:
  double last_[3] = {}, level_ = 0.0;
  int next_ = 0;
};

// For the log: how many of what was asked about are below each size.
struct Sizes {
  static constexpr float kSteps[] = {0.002f, 0.004f, 0.006f, 0.01f, 0.02f, 0.03f, 0.045f, 0.06f, 0.09f, 0.12f, 0.2f};
  static constexpr int kCount = sizeof(kSteps) / sizeof(kSteps[0]) + 1;
  uint32_t number[kCount] = {};
  void Count(float size) {
    int i = 0;
    while (i < kCount - 1 && !(size < kSteps[i])) ++i;
    ++number[i];
  }
};

}  // namespace me2nx::overload
