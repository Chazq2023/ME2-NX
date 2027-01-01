// ME2-NX (2027-01-01): while the thread that draws cannot keep up, what shows least is left out.
//
// In a wide fight that thread has 2,400 and more draws to make, 40 to 50 ms of work a frame (runs 14 and 15), and every other
// part of the console waits for it. The level says how far it is behind: 0 as long as a frame fits, and then nothing is
// left out; towards 1 the longer the frames take. First by it grows the size below which the depth pass leaves out an object
// (the picture stays the same), then what a lamp may add to the picture of an object and still be left out
// (me2nx_light_pass.cpp).
//
// The first rule for the lamps went by an object's size and the lamp's light alone, and was wrong (run 19, a clip of the
// user's): in a dark hall the only lamp on a crate five steps away is a dim one, so crates and people turned black and were
// lit at once when one came near. What the eye sees is how much of an object's own light a lamp is. So now: that part, times
// the object's size; never much for what is near; and a lamp goes and comes in steps over a third of a second, not at once.
//
// Sizes are the radius of an object as a part of its distance, as in me2nx_depth_pass.cpp: 0.01 is some 6 pixels at 540p.
//
// Kept free of the game's headers: tools/tests/overload tests it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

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

struct Lamp {
  float at[3], radius, falloff, brightness;  // brightness: of its brightest colour
  bool spot = false;
  float forward[3] = {}, outer = 0.0f, widen = 0.0f;  // a spot's: the cosine of its edge; 1 / (that of its full light - outer)
};
struct Object {
  float middle[3], half[3], radius;
};
// How bright a lamp is on an object: at most, on the side the player sees; and what that side has of it on the whole, for
// weighing other lamps against.
struct Light {
  float most, usual;
};
inline Light LightOn(const Lamp& lamp, const Object& o, const float (&eye)[3]) {
  float near2 = 0.0f, far2 = 0.0f, lamp2 = 0.0f, eye2 = 0.0f, both = 0.0f, along = 0.0f;
  for (int i = 0; i < 3; ++i) {
    const float l = lamp.at[i] - o.middle[i], e = eye[i] - o.middle[i], away = std::abs(l);
    const float n = std::max(0.0f, away - o.half[i]), f = away + o.half[i];
    near2 += n * n, far2 += f * f, lamp2 += l * l, eye2 += e * e, both += l * e, along -= l * lamp.forward[i];
  }
  const float r2 = lamp.radius * lamp.radius;
  const auto fade = [&](float d2) {  // as the shaders
    const float f = std::max(0.0f, 1.0f - d2 / r2);
    return f > 0.0f && lamp.falloff > 0.0f ? std::pow(f, lamp.falloff) : f > 0.0f ? 1.0f : 0.0f;
  };
  Light light{lamp.brightness * fade(near2), 0.0f};
  if (light.most <= 0.0f) return light;
  const float lamp_away = std::sqrt(lamp2), eye_away = std::sqrt(eye2);
  // The lamp is right at it: one part of it is lit and another not, and nothing can be said of what the others add where it is.
  if (!(lamp_away > 1.5f * o.radius)) return light;
  // At its middle; for what is large beside the lamp's reach (its far end has none of it) no more than half of the brightest.
  light.usual = std::min(lamp.brightness * fade(lamp2), 0.5f * (light.most + lamp.brightness * fade(far2)));
  if (lamp.spot) {
    const auto cone = [&](float cosine) {
      const float c = std::clamp((cosine - lamp.outer) * lamp.widen, 0.0f, 1.0f);
      return c * c;
    };
    const float c = std::clamp(along / lamp_away, -1.0f, 1.0f), s = std::sqrt(1.0f - c * c);
    const float s_wide = o.radius / lamp_away, c_wide = std::sqrt(1.0f - s_wide * s_wide);
    light.most *= c >= c_wide ? 1.0f : cone(c * c_wide + s * s_wide);
    light.usual *= cone(c);
  }
  // 1: the lamp is on the player's side of it, 0: behind it. The player right at it may look at any side.
  const float side = eye_away > 1.5f * o.radius ? 0.5f + 0.5f * both / (lamp_away * eye_away) : 0.5f;
  light.most *= std::max(0.25f, side);
  light.usual = std::min(light.usual * side, light.most);
  return light;
}

// zoom: FSceneView's +496, by which the game multiplies distances (less than 1 when it is zoomed in).
inline float SizeOf(const Object& o, const float (&eye)[3], float zoom) {
  float away = 0.0f;
  for (int i = 0; i < 3; ++i) away += (o.middle[i] - eye[i]) * (o.middle[i] - eye[i]);
  return o.radius / (std::max(std::sqrt(away), 0.5f * o.radius) * zoom);
}

// What an object of this size loses to the eye without a lamp: the lamp's part of its light, times its size. `others`: what it
// has from other lamps. They count for six times this one at most, so that what is near (a radius of some 170 pixels
// and more, by the limit in me2nx_light_pass.cpp) keeps every lamp, whatever is not known here: shadows, which way a wall looks.
inline float Shows(float size, float most, float others) {
  constexpr float kDark = 0.02f, kOthers = 6.0f;  // kDark: next to this much light nobody misses any
  return most > 0.0f ? size * most / (most + std::min(others, kOthers * most) + kDark) : 0.0f;
}

// The lamps on each object, by its number in the scene: what all of them gave it in the last frame.
class Lit {
 public:
  struct One {
    uint32_t object = 0, frame = 0, lamp = 0;
    float now = 0.0f, before = 0.0f;
    bool known = false;  // `before` is of a whole frame
    uint8_t part = 3;    // of this lamp, as Parts says
  };
  // The object's, for this frame; 0: a number that cannot be.
  One* At(uint32_t number, uint32_t object, uint32_t frame) {
    if (number >= 1u << 18) return nullptr;
    if (number >= all_.size()) all_.resize(number + 1024);
    One& o = all_[number];
    if (o.object != object || frame - o.frame > 8) o = {object, frame};
    else if (o.frame != frame) o.before = o.now, o.known = true, o.now = 0.0f, o.lamp = 0, o.frame = frame;
    return &o;
  }

 private:
  std::vector<One> all_;
};

// How much of each lamp each object gets: 3 thirds (all), 2, 1 or 0. It goes in seven frames and comes back in fourteen.
class Parts {
 public:
  static constexpr uint32_t kAll = 3;
  static constexpr float kBack = 1.35f;  // what is left out stays out until it would show clearly more than the limit
  // key: of the lamp and the object, not 0. known: whether `shows` is more than a guess (Lit); until then it has all of it.
  uint32_t Ask(uint32_t key, uint32_t frame, float shows, float limit, bool known) {
    One* const set = &all_[(key * 2654435761u) >> (32 - kBits) << 1];
    One* p = set[0].key == key ? set : set[1].key == key ? set + 1 : nullptr;
    if (!p || frame - p->frame > 8) {  // it has just come into view: nobody saw it otherwise
      if (!p) p = set + (frame - set[1].frame > frame - set[0].frame);
      *p = {key, frame, kWhole, false, true};
    } else if (p->frame == frame) {
      return Third(p->light);
    }
    p->frame = frame;
    p->out = known && shows < (p->out ? limit * kBack : limit);
    if (p->fresh) p->light = p->out ? 0 : kWhole, p->fresh = !known;
    else p->light = uint8_t(p->out ? std::max(0, p->light - 2) : std::min<int>(kWhole, p->light + 1));
    return Third(p->light);
  }

 private:
  static constexpr int kBits = 12;
  static constexpr uint8_t kWhole = 14;
  static uint32_t Third(uint32_t light) { return light == 0 ? 0 : light == kWhole ? 3 : light <= kWhole / 2 ? 1 : 2; }
  struct One {
    uint32_t key, frame;
    uint8_t light;
    bool out, fresh;
  };
  One all_[2 << kBits] = {};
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
