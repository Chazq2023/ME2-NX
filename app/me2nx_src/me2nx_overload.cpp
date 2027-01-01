// ME2-NX (2027-01-01): me2nx_overload.h in the game: the level at each Swap, and the lines in the log.
#include "me2nx_overload_state.h"

#include <chrono>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(me2nx_overload, true, "ME2/CPU",
                    "While the thread that draws needs longer than a frame, what shows least is left out: small objects in the "
                    "depth pass, lamps that change an object's look least; off = everything is drawn, as in the game");
REXCVAR_DECLARE(bool, me2nx_logging);  // me2nx_logging.cpp

namespace me2nx::overload {

Sizes g_depth, g_lamps, g_dark;
uint32_t g_lamps_all = 0, g_lamps_out = 0, g_lamps_part = 0;

namespace {

Level g_level;
uint32_t g_number = 1;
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

}  // namespace

float Now() { return g_level.Get(); }
uint32_t FrameNumber() { return g_number; }
bool Counting() { return REXCVAR_GET(me2nx_logging) && g_number % 16 == 0; }

void Frame(double work_ms) {
  if (REXCVAR_GET(me2nx_overload)) g_level.Frame(work_ms);
  else g_level = {};
  g_level_sum += g_level.Get(), g_work_sum += work_ms, ++g_frames;
  g_counted += Counting();
  ++g_number;
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last = Clock::now();
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(5)) return;
  last = now;
  if (REXCVAR_GET(me2nx_logging)) {
    REXLOG_INFO("[overload] {} frames: the drawing worked {:.1f} ms a frame, level {:.2f} (now {:.2f}); lamps on meshes a frame: "
                "{:.0f} looked at, {:.0f} left out, {:.0f} in part", g_frames, g_work_sum / g_frames, g_level_sum / g_frames,
                g_level.Get(), double(g_lamps_all) / g_frames, double(g_lamps_out) / g_frames, double(g_lamps_part) / g_frames);
    if (g_counted)
      REXLOG_INFO("[overload-sizes] a frame, below 2 4 6 10 20 30 45 60 90 120 200 thousandths and more: what a lamp shows on an "
                  "object{}; the size of those that lack one{}; the depth pass{}", List(g_lamps, g_counted), List(g_dark, g_counted),
                  List(g_depth, g_counted));
  }
  g_level_sum = g_work_sum = 0.0, g_frames = g_counted = g_lamps_all = g_lamps_out = g_lamps_part = 0;
}

}  // namespace me2nx::overload
