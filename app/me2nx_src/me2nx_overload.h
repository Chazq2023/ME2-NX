// ME2-NX (2027-01-01): while the thread that draws cannot keep up, what shows least is left out.
//
// In a wide fight that thread has 2,400 and more draws to make, 40 to 50 ms of work a frame (runs 14 and 15), and every other
// part of the console waits for it. The level says how far it is behind: 0 as long as a frame fits, and then nothing is
// left out; towards 1 the longer the frames take. By it grow the sizes below which the depth pass leaves out an object (the
// picture stays the same), a lamp does not light it (me2nx_light_pass.cpp) and it is not drawn at all (a few pixels).
//
// Sizes are the radius of an object as a part of its distance, as in me2nx_depth_pass.cpp: 0.01 is some 6 pixels at 540p.
//
// Kept free of the game's headers: tools/tests/overload tests it.
#pragma once
#include <algorithm>
#include <cmath>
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

// What was left out last time stays out until it is clearly larger than the limit, so that nothing flickers at it.
template <int kBits = 11>
class LeftOut {
 public:
  static constexpr float kBack = 1.35f;
  // Whether what is called `key` (not 0) and has this size is to be left out.
  bool Ask(uint32_t key, float size, float limit) {
    uint32_t& out = keys_[(key * 2654435761u) >> (32 - kBits)];
    const bool was = out == key, now = size < (was ? limit * kBack : limit);
    if (now) out = key;
    else if (was) out = 0;
    return now;
  }

 private:
  uint32_t keys_[1 << kBits] = {};
};

// How much a lamp does to the picture of an object: the size of what it lights there, smaller for a dim light.
struct Lamp {
  float at[3], radius, falloff, brightness;  // brightness: of its brightest colour
};
struct Object {
  float middle[3], half[3], radius;
};
// zoom: FSceneView's +496, by which the game multiplies distances (less than 1 when it is zoomed in).
inline float LampSize(const Lamp& lamp, const Object& o, const float (&eye)[3], float zoom) {
  float away = 0.0f, reach = 0.0f;
  for (int i = 0; i < 3; ++i) {
    const float e = o.middle[i] - eye[i], l = std::max(0.0f, std::abs(o.middle[i] - lamp.at[i]) - o.half[i]);
    away += e * e, reach += l * l;
  }
  away = std::sqrt(away);
  const float lit = std::min(o.radius, lamp.radius);
  if (!(away > 2.0f * o.radius)) return 1e9f;  // before the player's nose, or not a number
  const float fade = std::max(0.0f, 1.0f - reach / (lamp.radius * lamp.radius));  // at its nearest point, as the shaders
  const float light = lamp.brightness * (lamp.falloff > 0.0f ? std::pow(fade, lamp.falloff) : 1.0f);
  return lit / (away * zoom) * std::sqrt(std::max(0.0f, light));
}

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
