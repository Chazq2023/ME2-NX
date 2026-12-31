// ME1-NX (2026-12-31): 30 frames a second by the screen's own refresh, one of them in hand (me2nx_frame_queue.h).
//
// Who calls what:
// - the thread that follows the display's refresh (renut_engine/display_sync.cpp, the console's vsync event): Refresh.
//   Until this, no port of this line that has its frame cap on (me2_fps_limit) ever started that thread: the cap paced by
//   a timer of its own, which slides against the screen, and while an image was finished close to a refresh, every other
//   one was shown for three refreshes and the next for one;
// - the Swap hook's pacing (gpu/sa2_renut_pacing.cpp): Release, in place of the timer;
// - the renderer's present (gpu/backend/present.cpp): SwapInterval and Queued; at the end of its Swap item
//   (display_sync's NotePresented): FrameEnded.
// Without a refresh for 100 ms (sleep mode), or before the first, Release says 0 and the timer paces as it did.
#include "me2nx_frame_pacing.h"

#include <algorithm>
#include <atomic>
#include <tuple>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "me2nx_frame_queue.h"
#include "renut_engine/display_sync.h"
#include "renut_engine/gpu/backend/video.h"

REXCVAR_DECLARE(int32_t, me2_fps_limit);  // gpu/sa2_renut_pacing.cpp

static_assert(me2nx::FrameQueue::kLeadHalves == 5);  // the default below
REXCVAR_DEFINE_INT32(me2nx_frame_in_hand, 5, "ME2",
                     "Half refreshes (8.3 ms) between a frame's end and its place on the screen: what the GPU does not need "
                     "of them hides a frame of the game that takes too long. 4 to 7; 0 = off: each frame on a 30 fps timer "
                     "and its image shown as soon as it is there")
    .range(0, 7)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace me2nx::pacing {
namespace {

FrameQueue g_queue;
std::atomic<bool> g_in_use{false};  // a refresh has come, with the setting on

bool Wanted() {
  static const bool on = [] {
    const int32_t halves = REXCVAR_GET(me2nx_frame_in_hand);
    if (halves <= 0) return false;
    g_queue.SetLead(uint32_t(std::max(halves, 4)));
    return true;
  }();
  return on && REXCVAR_GET(me2_fps_limit) == 30;
}

// The refresh this wake-up belongs to. The event is never early, but the thread may get its core late: a time after the
// expected one moves the grid by at most 20 us, one before it at once.
uint64_t OnGrid(uint64_t now, uint64_t period) {
  static uint64_t last = 0;
  if (last && now > last) {
    const uint64_t n = (now - last + period / 2) / period;
    const uint64_t expected = last + std::max<uint64_t>(n, 1) * period;
    if (n >= 1 && n <= 4 && now + period / 3 > expected && now < expected + period / 3) {
      last = now < expected ? now : expected + std::min<uint64_t>(now - expected, 20'000);
      return last;
    }
  }
  return last = now;
}

}  // namespace

uint64_t Release(uint64_t now) {
  if (!Wanted()) return 0;
  banjo::display_sync::Start();  // the first call
  g_queue.Swapped();
  return g_queue.Release(now);
}

bool Refresh(uint64_t now, uint64_t period) {
  if (!Wanted()) return false;
  g_in_use.store(true, std::memory_order_relaxed);
  g_queue.Refresh(OnGrid(now, period), period, [](uint64_t index) { return renut::gpu::Video::PresentDone(index) != 0; });
  return true;
}

uint32_t SwapInterval() { return g_in_use.load(std::memory_order_relaxed) && Wanted() ? FrameQueue::kInterval : 1; }

void Queued(uint64_t index, double acquire_ms) { g_queue.Queued(index, acquire_ms > 2.0); }

void FrameEnded() { g_queue.FrameEnded(); }

bool OnScreen(uint64_t& images, uint64_t& since) {
  if (!g_in_use.load(std::memory_order_relaxed)) return false;
  std::tie(images, since) = g_queue.OnScreen();
  return images != 0;
}

std::string Report() {
  if (!g_in_use.load(std::memory_order_relaxed)) return {};
  const FrameQueue::Stats s = g_queue.Take();
  return fmt::format("images shown for 2 refreshes {}, for 3 {}, 4 {}, more {} (longest {}); the game's frames held for "
                     "their time {}, late {}; the count set right {} times (me2nx_frame_in_hand {})",
                     s.on_time, s.late1, s.late2, s.longer, s.longest, s.waited, s.at_once, s.corrected,
                     REXCVAR_GET(me2nx_frame_in_hand));
}

}  // namespace me2nx::pacing
