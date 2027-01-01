// ME2-NX (2027-01-01): me2nx_overload.h in the game: the level at each Swap, and the objects of a few pixels.
#include "me2nx_overload_state.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <string>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_overload, true, "ME2/CPU",
                    "While the thread that draws needs longer than a frame, what shows least is left out: the smallest objects, "
                    "the light of a lamp on small ones; off = everything is drawn, as in the game");
REXCVAR_DEFINE_INT32(me2nx_overload_object_size, 4, "ME2/CPU",
                     "At most: objects whose radius is less than this many thousandths of their distance are not drawn (10: some 6 "
                     "pixels)")
    .range(0, 100)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, me2nx_logging);  // me2nx_logging.cpp

REX_EXTERN(__imp__sub_82748C08);

namespace me2nx::overload {

Sizes g_depth, g_lamps, g_objects;
uint32_t g_lamps_out = 0, g_objects_out = 0;

namespace {

Level g_level;
LeftOut<> g_small;
double g_level_sum = 0.0, g_work_sum = 0.0;
uint32_t g_frames = 0, g_counted = 0;

std::string List(Sizes& s, uint32_t frames) {
  std::string t;
  for (int i = 0; i < Sizes::kCount; ++i) {
    t += fmt::format(" {}{:.0f}", i == Sizes::kCount - 1 ? "more " : "", double(s.number[i]) / std::max(frames, 1u));
    s.number[i] = 0;
  }
  return t;
}

uint32_t Load(const uint8_t* base, uint32_t va) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va)); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }

}  // namespace

float Now() { return g_level.Get(); }

bool Counting() {
  return REXCVAR_GET(me2nx_logging) && g_sa2_game_frames.load(std::memory_order_relaxed) % 16 == 0;
}

void Frame(double work_ms) {
  if (REXCVAR_GET(me2nx_overload)) g_level.Frame(work_ms);
  else g_level = {};
  g_level_sum += g_level.Get(), g_work_sum += work_ms, ++g_frames;
  g_counted += Counting();
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last = Clock::now();
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(5)) return;
  last = now;
  if (REXCVAR_GET(me2nx_logging)) {
    REXLOG_INFO("[overload] {} frames: the drawing worked {:.1f} ms a frame, level {:.2f} (now {:.2f}); left out a frame: "
                "{:.0f} small objects, {:.0f} lamps on objects", g_frames, g_work_sum / g_frames, g_level_sum / g_frames, g_level.Get(),
                double(g_objects_out) / g_frames, double(g_lamps_out) / g_frames);
    if (g_counted)
      REXLOG_INFO("[overload-sizes] a frame, below 2 4 6 10 20 30 45 60 90 120 200 thousandths and more: objects{}; lamps on objects{}; "
                  "the depth pass{}", List(g_objects, g_counted), List(g_lamps, g_counted), List(g_depth, g_counted));
  }
  g_level_sum = g_work_sum = 0.0, g_frames = g_counted = g_objects_out = g_lamps_out = 0;
}

// Umbra's walk found the object it stands at to be visible [command 48 of sub_82748C08(the walk, the command)]: the game puts
// all of it on its lists. The walk: +4 Umbra's answers, +48 of them the object's number; +36 the view. Left out here, the
// object is as if hidden: in the passes, for the lamps and for its own shadow on it.
bool LeaveOut(const uint8_t* base, uint32_t walk) {
  static const float most = float(REXCVAR_GET(me2nx_overload_object_size)) / 1000.0f;
  const float level = g_level.Get();
  const bool counting = Counting();
  if (!(level > 0.0f) && !counting) return false;
  const uint32_t number = Load(base, Load(base, walk + 4) + 48), view = Load(base, walk + 36);  // sub_82DCE450
  if (number == 0xFFFFFFFFu) return false;
  const uint32_t user = Load(base, Load(base, 0x833860C8) + number * 4);  // sub_82DCEE28: +0 the FPrimitiveSceneInfo
  if (!user) return false;
  const uint32_t object = Load(base, user);
  const float zoom = LoadF(base, view + 496);
  if (!object) return false;
  // Its short record in the scene, which the game reads next as well: +0 the object, +16 its middle, +40 its radius.
  const uint32_t record = Load(base, Load(base, walk + 44) + 1280) + Load(base, object + 32) * 56;
  if (Load(base, record) != object || !(LoadF(base, view + 396) > 0.0f) || !(zoom > 0.0f)) return false;  // no view from a point
  float away = 0.0f;
  for (uint32_t i = 0; i < 3; ++i) {
    const float d = LoadF(base, record + 16 + 4 * i) - LoadF(base, view + 384 + 4 * i);
    away += d * d;
  }
  const float size = LoadF(base, record + 40) / (zoom * std::sqrt(away));
  if (counting) g_objects.Count(size);
  const bool out = level > 0.0f && g_small.Ask(object, size, most * level);
  g_objects_out += out;
  return out;
}

}  // namespace me2nx::overload

REX_HOOK_RAW(sub_82748C08) {
  if (ctx.r4.u32 == 48 && me2nx::overload::LeaveOut(base, ctx.r3.u32)) return;
  __imp__sub_82748C08(ctx, base);
}
