// ME1-NX (2026-12-30): the frames of the game's own thread: their parts (me2nx_tick.h), the time loading gets in them, and
// what a test build says about them.
//
// Run 14 (handheld, CPU 1326 MHz) had stretches of up to a second at 18 to 25 fps in the busy fights. The GPU was not
// late; this thread had ~48 ms of work where the frames around had 20 to 25, and most of the stretches began at a garbage
// collection and had the SD card busy: an area going, the next one coming.
#include "me2nx_skeletons.h"
#include "me2nx_tick.h"

#include "me2nx_logging.h"

#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(me2nx_loading_budget, true, "ME2/CPU",
                    "Loading in play gets no more of a frame than the rest of it leaves; off = the game's fixed times")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_diag_tick, false, "ME2/Diagnostics",
                    "What the frames of the game's own thread were spent on: a [tick] line for the longest of each second "
                    "(over 30 ms) and for the average of every 10 s")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern std::atomic<uint64_t> g_sa2_game_frames;  // src/sa2_capture.cpp: counted at each Swap

REX_EXTERN(__imp__sub_82215080);  // FEngineLoop::Tick
REX_EXTERN(__imp__sub_822FE760);  // waits until the rendering thread has come as far as asked
REX_EXTERN(__imp__sub_82485D60);  // UWorld::Tick
REX_EXTERN(__imp__sub_82485058);  // the actors of one tick group
REX_EXTERN(__imp__sub_824514B8);  // USequence::UpdateOp
REX_EXTERN(__imp__sub_823A0268);  // the levels to show and hide
REX_EXTERN(__imp__sub_8231BAD0);  // UObject::ProcessAsyncLoading
REX_EXTERN(__imp__sub_824B88B0);  // UGameViewportClient::Draw

namespace {

using namespace me2nx::tick;

// A recording for a profile-guided build runs at a third of the speed: every frame would be late and nothing would load.
#if defined(SA2_PGO_GENERATE)
constexpr bool kRecording = true;
#else
constexpr bool kRecording = false;
#endif

// The least a frame loads: an area must be there when the player is.
constexpr double kLeastLoadingMs = 3.0;

constexpr const char* kNames[kParts] = {"engine", "world", "actors",  "level scripts", "levels", "loading",
                                        "waiting for a package", "deleting", "gc", "screens", "waited"};

struct Report {
  double worst = 0.0, worst_ms[kParts] = {}, worst_limit = 0.0;
  uint32_t worst_deleted = 0;
  uint64_t worst_frame = 0;
  Clock::time_point second{}, window{};
  double sum[kParts] = {};
  uint32_t ticks = 0, over = 0;
};
Report g_report;  // the game thread's

std::string Parts(const double* ms, double scale) {
  std::string text;
  for (int i = 0; i < kParts; ++i)
    if (ms[i] * scale >= 0.05) text += fmt::format("{} {} {:.1f}", text.empty() ? "" : ",", kNames[i], ms[i] * scale);
  return text;
}

void Tell(const State& s, double work) {
  Report& r = g_report;
  const auto now = s.since;
  if (r.ticks == 0 && r.window == Clock::time_point{}) r.window = r.second = now;
  ++r.ticks;
  r.over += work > kFrameMs;
  for (int i = 0; i < kParts; ++i) r.sum[i] += s.ms[i];
  if (work > r.worst) {
    r.worst = work;
    std::copy(s.ms, s.ms + kParts, r.worst_ms);
    r.worst_limit = s.loading_limit;
    r.worst_deleted = s.deleted;
    r.worst_frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  }
  if (now - r.second >= std::chrono::seconds(1)) {
    if (r.worst > 30.0)
      REXLOG_INFO("[tick] the longest of the last second, frame {}: {:.1f} ms:{}; loading was given {:.1f}, {} objects "
                  "deleted, usual {:.1f}",
                  r.worst_frame, r.worst, Parts(r.worst_ms, 1.0), r.worst_limit, r.worst_deleted, s.usual);
    r.worst = 0.0;
    r.second = now;
  }
  if (now - r.window >= std::chrono::seconds(10)) {
    REXLOG_INFO("[tick] {} frames, {} over 33.3 ms; the average (ms):{}", r.ticks, r.over, Parts(r.sum, 1.0 / r.ticks));
    std::fill(r.sum, r.sum + kParts, 0.0);
    r.ticks = r.over = 0;
    r.window = now;
    if (const std::string skeletons = me2nx::skeletons::Report(); !skeletons.empty()) REXLOG_INFO("[skeletons] {}", skeletons);
  }
}

}  // namespace

// void FEngineLoop::Tick() [sub_82215080]
REX_HOOK_RAW(sub_82215080) {
  State& s = g_state;
  std::fill(s.ms, s.ms + kParts, 0.0);
  ++s.ticks;
  s.deleted = 0;
  s.loading_limit = 0.0;
  s.part = kEngine;
  s.since = Clock::now();
  s.thread.store(&ctx, std::memory_order_relaxed);
  __imp__sub_82215080(ctx, base);
  Switch(kEngine);
  s.thread.store(nullptr, std::memory_order_relaxed);

  double work = -s.ms[kWait];
  for (const double ms : s.ms) work += ms;
  const double usual = std::min(work - s.ms[kLoading] - s.ms[kBlocking] - s.ms[kPurge] - s.ms[kGc], kUsualMost);
  s.usual = std::max(usual, s.usual + (usual - s.usual) * 0.1);
  static const bool tell = REXCVAR_GET(me2nx_diag_tick);
  if (tell || me2nx::logging::On()) Tell(s, work);
}

// UBOOL UObject::ProcessAsyncLoading(UBOOL bUseTimeLimit, FLOAT seconds) [sub_8231BAD0]
REX_HOOK_RAW(sub_8231BAD0) {
  const bool limited = ctx.r3.u32 != 0;
  const Scope part(&ctx, limited ? kLoading : kBlocking);
  if (limited && part.inside()) {
    static const bool budget = REXCVAR_GET(me2nx_loading_budget);
    double ms = ctx.f1.f64 * 1000.0;
    if (budget && !kRecording) ms = Limit(ms, kLeastLoadingMs);
    g_state.loading_limit += ms;
    ctx.f1.f64 = double(float(ms / 1000.0));
  }
  __imp__sub_8231BAD0(ctx, base);
}

#define ME2NX_TICK_PART(function, part)  \
  REX_HOOK_RAW(function) {             \
    const Scope scope(&ctx, part);     \
    __imp__##function(ctx, base);      \
  }

ME2NX_TICK_PART(sub_822FE760, kWait)
ME2NX_TICK_PART(sub_82485D60, kWorld)
ME2NX_TICK_PART(sub_82485058, kActors)
ME2NX_TICK_PART(sub_824514B8, kScripts)
ME2NX_TICK_PART(sub_823A0268, kStreaming)
ME2NX_TICK_PART(sub_824B88B0, kScreens)
