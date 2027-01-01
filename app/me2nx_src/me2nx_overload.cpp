// ME2-NX (2027-01-01): me2nx_overload.h in the game: the level at each Swap, and the lines in the log.
#include "me2nx_overload_state.h"

#include <chrono>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(me2nx_overload, true, "ME2/CPU",
                    "While the thread that draws needs longer than a frame, the depth pass leaves out more small objects (the "
                    "picture stays the same); off = always by me2nx_depth_pass_min_size");
REXCVAR_DECLARE(bool, me2nx_logging);  // me2nx_logging.cpp

namespace me2nx::overload {

Sizes g_depth;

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
    REXLOG_INFO("[overload] {} frames: the drawing worked {:.1f} ms a frame, level {:.2f} (now {:.2f})", g_frames,
                g_work_sum / g_frames, g_level_sum / g_frames, g_level.Get());
    if (g_counted)
      REXLOG_INFO("[overload-sizes] the depth pass, a frame, below 2 4 6 10 20 30 45 60 90 120 200 thousandths and more:{}",
                  List(g_depth, g_counted));
  }
  g_level_sum = g_work_sum = 0.0, g_frames = g_counted = 0;
}

}  // namespace me2nx::overload
