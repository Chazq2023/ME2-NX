// What a lamp lights of a box (app/me2nx_src/me2nx_light_reach.h) against many points of the box tried one by one: no box
// with a lit point in view may be left out, and most of those without one should be.
// c++ -std=c++20 -O2 -I app/me2nx_src test.cpp
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

#include "me2nx_light_reach.h"
using namespace me2nx::light;

int main() {
  std::mt19937 random(7);
  const auto any = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
  uint64_t wrong = 0, lit = 0, dark = 0, left_out = 0, sphere_kept = 0;
  std::vector<std::pair<Reach, Box>> cases;
  for (int n = 0; n < 60000; ++n) {
    Lamp lamp{{any(-9000, 9000), any(-9000, 9000), any(-2000, 2000)}, any(100, 3000)};
    if ((lamp.cone = n % 3 != 0)) {
      float w[3] = {any(-1, 1), any(-1, 1), any(-1, 1)};
      if (n % 7 == 0) w[0] = w[1] = 0, w[2] = -1;  // straight down, as most are
      const float l = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]), angle = any(0.05f, 1.55f);
      for (int i = 0; i < 3; ++i) lamp.way[i] = w[i] / l;
      lamp.cos = std::cos(angle), lamp.sin = std::sin(angle);
    }
    // A view from a point near the lamp: an eye, a direction, 90 degrees wide.
    View view;
    if (n % 2) {
      const float yaw = any(0, 6.283f), c = std::cos(yaw), s = std::sin(yaw), t = 0.7071f;
      const float eye[3] = {lamp.at[0] + any(-3000, 3000), lamp.at[1] + any(-3000, 3000), lamp.at[2] + any(-500, 500)};
      const float ways[5][3] = {{t * (c - s), t * (s + c), 0}, {t * (c + s), t * (s - c), 0}, {t * c, t * s, t}, {t * c, t * s, -t}, {c, s, 0}};
      for (const auto& w : ways) {
        float* p = view.plane[view.planes++];
        p[0] = w[0], p[1] = w[1], p[2] = w[2], p[3] = -(w[0] * eye[0] + w[1] * eye[1] + w[2] * eye[2]);
      }
    }
    // A box that the game's own test, ball against ball, would take.
    Box box;
    const float size = any(5, 2500), flat = n % 5 == 0 ? 0.0f : any(0.01f, 1.0f);
    float r2 = 0, d2 = 0;
    for (int i = 0; i < 3; ++i) {
      const float half = size * (i == n % 3 ? flat : any(0.1f, 1.0f)), mid = lamp.at[i] + any(-1, 1) * (lamp.radius + half);
      box.low[i] = mid - half, box.high[i] = mid + half;
      r2 += half * half, d2 += (mid - lamp.at[i]) * (mid - lamp.at[i]);
    }
    const float together = std::sqrt(r2) + lamp.radius;
    if (d2 > together * together) continue;
    ++sphere_kept;
    Reach reach;
    reach.Set(lamp, view);
    const bool says = reach.Lights(box);
    bool seen = false;
    for (int k = 0; k < 3000 && !seen; ++k) {
      float p[3], f[3], away = 0, along = 0;
      for (int i = 0; i < 3; ++i) {
        const float u = any(0, 1);  // corners and faces too
        p[i] = k < 8 ? ((k >> i) & 1 ? box.high[i] : box.low[i]) : box.low[i] + (u < 0.1f ? 0 : u > 0.9f ? 1 : u) * (box.high[i] - box.low[i]);
        f[i] = p[i] - lamp.at[i], away += f[i] * f[i], along += f[i] * lamp.way[i];
      }
      seen = away < lamp.radius * lamp.radius && (!lamp.cone || along > lamp.cos * std::sqrt(away));
      for (int q = 0; q < view.planes && seen; ++q)
        seen = p[0] * view.plane[q][0] + p[1] * view.plane[q][1] + p[2] * view.plane[q][2] + view.plane[q][3] >= 0;
    }
    lit += seen, dark += !seen;
    wrong += seen && !says, left_out += !seen && !says;
    cases.emplace_back(reach, box);
  }
  const auto start = std::chrono::steady_clock::now();
  uint64_t yes = 0;
  for (int k = 0; k < 20; ++k)
    for (const auto& [reach, box] : cases) yes += reach.Lights(box);
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 20 / cases.size();
  std::printf("%llu boxes the game's test takes: %llu lit, %llu not; of those %llu left out (%.0f %%); WRONGLY left out: %llu; %.0f ns each [%llu]\n",
              (unsigned long long)sphere_kept, (unsigned long long)lit, (unsigned long long)dark, (unsigned long long)left_out,
              100.0 * left_out / std::max<uint64_t>(1, dark), (unsigned long long)wrong, ns, (unsigned long long)yes);
  std::puts(wrong ? "WRONG" : "all right");
  return wrong != 0;
}
