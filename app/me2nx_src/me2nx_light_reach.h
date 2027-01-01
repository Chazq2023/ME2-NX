// ME2-NX (2027-01-01): whether a lamp lights anything of a box that the player sees (me2nx_light_pass.cpp).
//
// What a point light lights is a ball, what a spot light lights is the part of that ball inside its cone. The box is cut into
// halves until each piece is clearly outside [nothing of it is lit and in view] or some point of it is clearly inside. What is
// not clear after kCuts halvings counts as lit: a wrong "no" would be seen, a wrong "yes" only costs a draw.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace me2nx::light {

struct Box {
  float low[3], high[3];
};

struct Lamp {
  float at[3], radius;
  bool cone = false;                  // a spot light:
  float way[3] = {}, cos = 0, sin = 1;  // the way it shines (length 1), and its outer angle, less than 90 degrees
};

// A point is in view if x * p[0] + y * p[1] + z * p[2] + p[3] >= 0 for each plane.
struct View {
  float plane[5][4];
  int planes = 0;
};

class Reach {
 public:
  static constexpr int kCuts = 4;

  void Set(const Lamp& lamp, const View& view) {
    lamp_ = lamp;
    view_ = view;
    for (int i = 0; i < 3; ++i) {
      // The ball's box; of a cone, how far the cap goes along each axis, or the lamp itself.
      float low = -1.0f, high = 1.0f;
      if (lamp.cone) {
        const float c = std::clamp(lamp.way[i], -1.0f, 1.0f), s = std::sqrt(std::max(0.0f, 1.0f - c * c));
        high = c >= lamp.cos ? 1.0f : std::max(0.0f, c * lamp.cos + s * lamp.sin);
        low = -c >= lamp.cos ? -1.0f : std::min(0.0f, c * lamp.cos - s * lamp.sin);
      }
      const float spare = 1e-3f * lamp.radius + 1e-6f * std::abs(lamp.at[i]);
      bounds_.low[i] = lamp.at[i] + low * lamp.radius - spare;
      bounds_.high[i] = lamp.at[i] + high * lamp.radius + spare;
    }
  }

  // Whether the lamp lights any of the box that is in view.
  bool Lights(const Box& box) const {
    Box part;
    for (int i = 0; i < 3; ++i) {
      part.low[i] = std::max(box.low[i], bounds_.low[i]);
      part.high[i] = std::min(box.high[i], bounds_.high[i]);
      if (!(part.low[i] <= part.high[i])) return false;
    }
    return Any(part, kCuts);
  }

 private:
  bool Any(const Box& b, int cuts) const {
    float mid[3], half[3], from[3];
    for (int i = 0; i < 3; ++i) {
      mid[i] = 0.5f * (b.low[i] + b.high[i]);
      half[i] = 0.5f * (b.high[i] - b.low[i]);
      from[i] = mid[i] - lamp_.at[i];
    }
    bool inside = true;
    for (int p = 0; p < view_.planes; ++p) {
      const float* n = view_.plane[p];
      const float d = n[0] * mid[0] + n[1] * mid[1] + n[2] * mid[2] + n[3];
      const float r = std::abs(n[0]) * half[0] + std::abs(n[1]) * half[1] + std::abs(n[2]) * half[2];
      if (d + r < 0.0f) return false;
      inside &= d >= 0.0f;
    }
    float nearest = 0.0f;
    for (int i = 0; i < 3; ++i) {
      const float d = std::max(0.0f, std::abs(from[i]) - half[i]);
      nearest += d * d;
    }
    const float reach = lamp_.radius * lamp_.radius;
    if (nearest > reach) return false;
    const float away = from[0] * from[0] + from[1] * from[1] + from[2] * from[2];
    inside &= away <= reach;
    if (lamp_.cone) {
      const float along = from[0] * lamp_.way[0] + from[1] * lamp_.way[1] + from[2] * lamp_.way[2];
      const float aside = std::sqrt(std::max(0.0f, away - along * along));
      const float outside = aside * lamp_.cos - along * lamp_.sin;  // how far outside the cone's surface, or less
      const float ball = std::sqrt(half[0] * half[0] + half[1] * half[1] + half[2] * half[2]);
      if (outside > ball * 1.0001f + 1e-4f * lamp_.radius) return false;
      inside &= outside <= 0.0f;
    }
    if (inside || cuts == 0) return true;
    const int longest = half[0] >= half[1] ? (half[0] >= half[2] ? 0 : 2) : (half[1] >= half[2] ? 1 : 2);
    Box one = b, two = b;
    one.high[longest] = two.low[longest] = mid[longest];
    return Any(one, cuts - 1) || Any(two, cuts - 1);
  }

  Lamp lamp_{};
  View view_{};
  Box bounds_{};
};

}  // namespace me2nx::light
