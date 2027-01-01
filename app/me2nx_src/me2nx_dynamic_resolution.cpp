// DAO-NX (2026-12-29, gpu-occlusion): dynamic resolution, an on/off row of the options menu (L+R+Minus), off unless
// the user turns it on. The user: "We also wanted to add dynamic resolution", "this should be an on/off toggle in our
// settings", "for docked it should go to 540p, for handheld it should go to 480p as the lowest".
//
// WHAT
//   With me2nx_dynamic_resolution on, the scene's height moves between the one chosen in the menu (sa2_render_height_*,
//   the top) and the mode's floor (480 handheld, 540 docked), a step at a time over the heights Renut draws at (480,
//   540, 720, 1080: RenderScale codes 1, 4, 0, 2). FSR (EASU + RCAS) still upscales to the screen's 720p / 1080p at
//   every step; only the scene's own resolution moves.
//
// HOW (after the governor of SvR2007-NX's renut_nx_ultimate_base, ports 52 / 119 / 255: GPU-time driven, slow up,
// game frames only; written again for DAO's two or three steps)
//   At each Swap (LatchResolutionScaleLocked, the render thread) it looks at the GPU's time a frame (video.cpp's
//   command-list spans, about the last half second: banjo::renut_gpu::RecentGpuFrameMs; the waits for the CPU left out),
//   so a frame held back by the CPU never lowers the resolution:
//   - down a step when the GPU has taken more than me2nx_dynamic_down_ms (32.0: 30 fps is 33.3 ms) for
//     me2nx_dynamic_down_s (0.5 s);
//     ME1-NX (2026-12-30, run 6): or when the last four frames took more than me2nx_dynamic_fast_down_ms (33.5) for
//     me2nx_dynamic_fast_down_s (0.15 s): at the cutscene's cuts to the Normandy's deck (22 to 37 ms) the half second's
//     average and its wait were a second of 35 to 45 ms frames; a single long frame at a cut does not reach it;
//   - up a step when the GPU's time, as it would be at the step above, stays under me2nx_dynamic_up_ms (30.5) for
//     me2nx_dynamic_up_s (2 s): the time now, of which me2nx_dynamic_scaled_share (0.7) grows with the pixels and the rest
//     (FSR, the HUD, the shadow map, per-draw work) does not;
//   - at least me2nx_dynamic_hold_s (5 s) after the last change before going up, twice as long (up to 40 s) after an up
//     that had to come down again within 10 s, back to 5 s after 30 s without a change;
//   - a change of height makes the scene's targets again at their next use (one long frame, ~75 ms in run 29's menu
//     switches), hence the holds.
//   A change of mode (docked / handheld), of the menu's height, or turning it on or off starts again at the top.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "renut_engine/gpu/banjo_renut_tuning.h"

REXCVAR_DEFINE_BOOL(me2nx_dynamic_resolution, false, "ME2/Renderer",
                    "Dynamic resolution (options menu): the scene's height drops a step, down to 480p handheld / 540p "
                    "docked, while the GPU cannot keep 30 fps, and goes back up to sa2_render_height_* when it can");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_down_ms, 32.0, "ME2/Renderer",
                      "Dynamic resolution: a step down when the GPU's time a frame stays above this (ms)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_down_s, 0.5, "ME2/Renderer",
                      "Dynamic resolution: how long the GPU's time must stay above me2nx_dynamic_down_ms (s)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_fast_down_ms, 33.5, "ME2/Renderer",
                      "Dynamic resolution: a step down at once when the GPU's last four frames stay above this (ms); 0 = "
                      "only me2nx_dynamic_down_ms");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_fast_down_s, 0.15, "ME2/Renderer",
                      "Dynamic resolution: how long the last four frames' time must stay above me2nx_dynamic_fast_down_ms (s)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_up_ms, 30.5, "ME2/Renderer",
                      "Dynamic resolution: a step up when the GPU's time, as it would be one step higher, stays under "
                      "this (ms)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_up_s, 2.0, "ME2/Renderer",
                      "Dynamic resolution: how long the room for a step up must last (s)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_hold_s, 5.0, "ME2/Renderer",
                      "Dynamic resolution: the least time after a change before a step up (s)");
REXCVAR_DEFINE_DOUBLE(me2nx_dynamic_scaled_share, 0.7, "ME2/Renderer",
                      "Dynamic resolution: the share of the GPU's time that grows with the scene's pixels (the guess "
                      "for a step up)");

namespace banjo::renut_gpu {

namespace {

using Clock = std::chrono::steady_clock;

// The heights Renut's scene draws at, lowest first (RenderScale codes 1, 4, 0, 2 over the game's 720).
constexpr int32_t kHeights[] = {480, 540, 720, 1080};
constexpr int32_t kFloorHandheld = 480, kFloorDocked = 540;

struct Governor {
  bool on = false;
  bool docked = false;
  int32_t top = 0;      // the menu's height for the mode
  int32_t height = 0;   // the height now
  Clock::time_point changed{}, over_since{}, room_since{}, quick_since{};
  bool over = false, room = false, quick = false;
  bool last_was_up = false;
  double hold_s = 0.0;
  // The 10 s report.
  Clock::time_point report{};
  double seconds_at[4] = {};
  uint32_t ups = 0, downs = 0;
  Clock::time_point last_tick{};
};
Governor g;

std::atomic<int32_t> g_height_now{0};

int IndexOf(int32_t height) {
  for (int i = 0; i < int(std::size(kHeights)); ++i)
    if (kHeights[i] == height)
      return i;
  return -1;
}

void Report(Clock::time_point now) {
  if (g.report == Clock::time_point{}) {
    g.report = now;
    return;
  }
  if (now - g.report < std::chrono::seconds(10))
    return;
  const double span = std::chrono::duration<double>(now - g.report).count();
  REXLOG_INFO("[dynres] {:.1f} s ({} mode, {}p down to {}p): 480p {:.1f} s, 540p {:.1f} s, 720p {:.1f} s, 1080p {:.1f} s; "
              "{} down, {} up; GPU {:.1f} ms a frame now; next up waits at least {:.0f} s",
              span, g.docked ? "docked" : "handheld", g.top, g.docked ? kFloorDocked : kFloorHandheld, g.seconds_at[0],
              g.seconds_at[1], g.seconds_at[2], g.seconds_at[3], g.downs, g.ups, RecentGpuFrameMs(), g.hold_s);
  g.report = now;
  for (double& s : g.seconds_at)
    s = 0.0;
  g.ups = g.downs = 0;
}

void Change(int32_t to, Clock::time_point now, float gpu_ms, double predicted_ms) {
  const bool up = to > g.height;
  static const double base_hold = REXCVAR_GET(me2nx_dynamic_hold_s);
  if (!up && g.last_was_up && now - g.changed < std::chrono::seconds(10))
    g.hold_s = std::min(40.0, std::max(base_hold, g.hold_s) * 2.0);  // the step up did not hold: wait longer
  if (up)
    REXLOG_INFO("[dynres] {}p -> {}p: GPU {:.1f} ms a frame, about {:.1f} ms expected at {}p", g.height, to, gpu_ms,
                predicted_ms, to);
  else
    REXLOG_INFO("[dynres] {}p -> {}p: GPU {:.1f} ms a frame", g.height, to, gpu_ms);
  (up ? g.ups : g.downs) += 1;
  g.last_was_up = up;
  g.height = to;
  g.changed = now;
  g.over = g.room = g.quick = false;
}

}  // namespace

int32_t Me2nxDynamicHeight(bool docked, int32_t chosen) {
  const bool on = REXCVAR_GET(me2nx_dynamic_resolution);
  const Clock::time_point now = Clock::now();
  const int32_t floor = docked ? kFloorDocked : kFloorHandheld;
  if (!on || IndexOf(chosen) < 0 || chosen <= floor) {
    if (g.on)
      REXLOG_INFO("[dynres] off: {}p", chosen);
    g.on = false;
    g_height_now.store(0, std::memory_order_relaxed);
    return chosen;
  }
  static const double base_hold = REXCVAR_GET(me2nx_dynamic_hold_s);
  if (!g.on || g.docked != docked || g.top != chosen) {
    REXLOG_INFO("[dynres] on, {} mode: {}p, down to {}p while the GPU cannot keep 30 fps", docked ? "docked" : "handheld",
                chosen, floor);
    g.on = true;
    g.docked = docked;
    g.top = chosen;
    g.height = chosen;
    g.changed = now;
    g.over = g.room = g.quick = g.last_was_up = false;
    g.hold_s = base_hold;
    g.last_tick = now;
  }
  // Time at each height, for the report.
  if (g.last_tick != Clock::time_point{}) {
    const int i = IndexOf(g.height);
    if (i >= 0)
      g.seconds_at[i] += std::chrono::duration<double>(now - g.last_tick).count();
  }
  g.last_tick = now;
  Report(now);

  static const double down_ms = REXCVAR_GET(me2nx_dynamic_down_ms);
  static const double down_s = REXCVAR_GET(me2nx_dynamic_down_s);
  static const double up_ms = REXCVAR_GET(me2nx_dynamic_up_ms);
  static const double up_s = REXCVAR_GET(me2nx_dynamic_up_s);
  static const double share = std::clamp(REXCVAR_GET(me2nx_dynamic_scaled_share), 0.0, 1.0);
  const float gpu_ms = RecentGpuFrameMs();
  const double since_change = std::chrono::duration<double>(now - g.changed).count();
  if (gpu_ms <= 0.0f || since_change < 1.0) {  // no figure yet, or still the frames of the old height in it
    g_height_now.store(g.height, std::memory_order_relaxed);
    return g.height;
  }
  // Back to the usual hold after a long calm.
  if (since_change > 30.0)
    g.hold_s = base_hold;

  const int i = IndexOf(g.height);
  // Down, quickly: the last few frames are clearly over (run 6).
  static const double fast_ms = REXCVAR_GET(me2nx_dynamic_fast_down_ms);
  static const double fast_s = REXCVAR_GET(me2nx_dynamic_fast_down_s);
  const float quick_ms = QuickGpuFrameMs();
  if (g.height > floor && i > 0 && fast_ms > 0.0 && quick_ms > fast_ms) {
    if (!g.quick) {
      g.quick = true;
      g.quick_since = now;
    } else if (std::chrono::duration<double>(now - g.quick_since).count() >= fast_s) {
      Change(kHeights[i - 1], now, quick_ms, 0.0);
      g_height_now.store(g.height, std::memory_order_relaxed);
      return g.height;
    }
  } else {
    g.quick = false;
  }
  // Down.
  if (g.height > floor && i > 0 && gpu_ms > down_ms) {
    if (!g.over) {
      g.over = true;
      g.over_since = now;
    } else if (std::chrono::duration<double>(now - g.over_since).count() >= down_s) {
      Change(kHeights[i - 1], now, gpu_ms, 0.0);
      g_height_now.store(g.height, std::memory_order_relaxed);
      return g.height;
    }
  } else {
    g.over = false;
  }
  // Up.
  if (g.height < g.top && i + 1 < int(std::size(kHeights))) {
    const double ratio = double(kHeights[i + 1]) * kHeights[i + 1] / (double(g.height) * g.height);
    const double predicted = gpu_ms * (1.0 + share * (ratio - 1.0));
    if (predicted < up_ms && since_change >= g.hold_s) {
      if (!g.room) {
        g.room = true;
        g.room_since = now;
      } else if (std::chrono::duration<double>(now - g.room_since).count() >= up_s) {
        Change(kHeights[i + 1], now, gpu_ms, predicted);
      }
    } else {
      g.room = false;
    }
  }
  g_height_now.store(g.height, std::memory_order_relaxed);
  return g.height;
}

int32_t Me2nxDynamicHeightNow() {
  return g_height_now.load(std::memory_order_relaxed);
}

}  // namespace banjo::renut_gpu
