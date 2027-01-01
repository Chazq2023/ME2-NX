// ME2-NX (2027-01-01): UE3's scene captures in every second frame while the frames take too long (me2nx_capture_rate.h).
#include "me2nx_scene_captures.h"

#include <bit>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_capture_rate.h"
#include "renut_engine/gpu/banjo_renut_select.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_capture_half_rate, true, "ME2/Renderer",
                    "Mirrors and other pictures of the scene inside the scene are drawn in every second frame while the "
                    "frames take longer than 1/30 s")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace me2nx::captures {
namespace {

CaptureRate g_rate;  // UE3's rendering thread only, as the counts
uint32_t g_drawn = 0, g_left_out = 0, g_frames = 0;

uint32_t LoadBE(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}

}  // namespace

void FrameWork(double work_ms) {
  g_rate.Frame(work_ms);
  if (++g_frames < 300) return;
  if (g_drawn || g_left_out)
    REXLOG_INFO("[captures] {} frames: {} pictures of the scene inside the scene drawn, {} left out (me2nx_capture_half_rate)",
                g_frames, g_drawn, g_left_out);
  g_frames = g_drawn = g_left_out = 0;
}

// Whether it is time for a capture [sub_824ED860(the capture, the views: +0 an array of them, +4 how many, +28 the time)]. A
// view: +64 the view matrix (its third column is where the camera looks), +384 where it is.
bool LeaveOut(const uint8_t* base, uint32_t capture, uint32_t views) {
  static const bool on = REXCVAR_GET(me2nx_capture_half_rate);
  if (!on || !LoadBE(base, views + 4)) return false;
  const uint32_t view = LoadBE(base, LoadBE(base, views));
  const auto at = [&](uint32_t offset) { return std::bit_cast<float>(LoadBE(base, view + offset)); };
  const float eye[3] = {at(384), at(388), at(392)}, forward[3] = {at(72), at(88), at(104)};
  const bool skip = g_rate.Skip(capture, g_sa2_game_frames.load(std::memory_order_relaxed), eye, forward);
  ++(skip ? g_left_out : g_drawn);
  return skip;
}

}  // namespace me2nx::captures

REX_EXTERN(__imp__sub_824ED860);
BANJO_RENUT_HOOK_RAW(sub_824ED860) {
  const uint32_t capture = ctx.r3.u32, views = ctx.r4.u32;
  __imp__sub_824ED860(ctx, base);
  if ((ctx.r3.u32 & 0xFF) && me2nx::captures::LeaveOut(base, capture, views)) ctx.r3.u64 = 0;
}
