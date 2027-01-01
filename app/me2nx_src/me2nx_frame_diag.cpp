// DAO-NX (2026-12-28, cpu-fight-diag): frame-time diagnostics for DAO, after Lazarus's app/me2_src/me2_frame_diag.cpp
// (GPL-3.0, as the rest of this tree).
//
// Run 21's sampling session (handheld, CPU 1224 MHz, one fight): the 10 s windows around the fight lost their frames
// to single freezes of 0.8-1.1 s ("most 1130 ms" Swap to Swap, only 5-10 frames late otherwise), and the stack
// sampler's report could not say what the threads did in them: nothing handed it the long frames. Here:
//
// - me2nx_diag_spike_ms: a frame (Swap to Swap on the Swap's thread, the frame observer of sa2_renut_pacing.cpp) at least
//   this long gets a "[spike]" line: the frames before it and what happened since the previous Swap (the game's file
//   reads and opens with their time inside the SD calls; run 21 had no shader compiles in play). On the
//   Switch its interval also goes to the stack sampler (RexSwitchPerfHitch): with switch_profile_stacks on,
//   rex_profile.log then says what every sampled thread was doing in it ("during the hitches").
// - "[frames]" every 10 s: the frames over 34 / 50 / 67 / 100 / 250 ms (one, two, three, six, fifteen missed
//   refreshes), the worst, and the file reads of the window.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

#include "me2nx_frame_diag.h"
#include "me2nx_frame_pacing.h"
#include "me2nx_overload_state.h"
#include "me2nx_scene_captures.h"
#include "me2nx_logging.h"
#include "renut_engine/gpu/banjo_renut_deko3d.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#include "renut_engine/gpu/sa2_renut_pacing.h"

#if REX_PLATFORM_SWITCH
#include <switch.h>
// sdk/src/ui/switch_perf.cpp: a long frame's interval (armGetSystemTick ticks).
extern "C" void RexSwitchPerfHitch(uint64_t start, uint64_t end);
// The same file: the busiest threads since the previous call.
extern "C" void RexSwitchPerfThreadsSince(char *out, size_t size, double min_ms);
// The same file: where the time of the game's two most important threads went since the previous call.
extern "C" bool RexSwitchPerfWatched(int which, double ms[5]);
// The same file: how long one of them (2: the renderer's thread) was not waiting, since the previous call.
extern "C" bool RexSwitchPerfBusy(int which, double *ms);
extern "C" int RexSwitchCurrentCore(void);  // sdk/src/core/threading_switch.cpp
#endif

// sdk/src/kernel/xboxkrnl/xboxkrnl_io.cpp: the game's file IO totals since the start.
extern "C" void RexIoTotals(uint64_t *reads, uint64_t *bytes, uint64_t *us_reads, uint64_t *opens, uint64_t *us_opens);
extern std::atomic<uint64_t> g_sa2_game_frames;  // src/sa2_capture.cpp: counted at each Swap

REXCVAR_DEFINE_INT32(me2nx_diag_spike_ms, 45, "ME2/Diagnostics",
                     "A frame at least this long (Swap to Swap) gets a [spike] line and, on the Switch, goes to the "
                     "stack sampler's \"during the hitches\" section; 0 = off (the [frames] line stays)")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(me2nx_diag_spike_threads, false, "ME2/Diagnostics",
                    "A [spike] line also says which threads were busy in that frame (Switch; one kernel call a thread "
                    "and frame)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

using Clock = std::chrono::steady_clock;

struct Io {
  uint64_t reads = 0, bytes = 0, us_reads = 0, opens = 0, us_opens = 0;
};
Io ReadIo() {
  Io io;
  RexIoTotals(&io.reads, &io.bytes, &io.us_reads, &io.opens, &io.us_opens);
  return io;
}

struct State {
  bool init = false;
  Clock::time_point window_start{};
  Io io{}, w_io{};
  banjo::renut_gpu::deko3d::ShaderReads shaders{};
  renut::gpu::RenderThreadBuilds builds{};
  double recent[6] = {};
  uint32_t frames = 0, over34 = 0, over50 = 0, over67 = 0, over100 = 0, over250 = 0, spikes = 0, spikes_dropped = 0;
  double worst = 0.0, work_sum = 0.0;
  double watched[2][5] = {};  // the main thread's and the drawing thread's time (Watched)
  uint32_t on_core[4] = {};   // at how many Swaps the drawing thread was on each core
};
State g_state;  // the Swap's thread only

// gpu-fsr-shadows (2026-12-28): the options menu's frame counter (me2nx_show_fps): the frames of the last half second.
// ME1-NX (2026-12-31): the images the screen showed, where that is known (me2nx_frame_pacing.h), not the game's frames: with
// one in hand the two are not the same.
struct Counter {
  bool init = false;
  Clock::time_point start{};
  uint32_t frames = 0;
  double worst = 0.0;
  uint64_t images = 0, since = 0;  // on the screen when the half second began
};
Counter g_counter;  // the Swap's thread only
std::atomic<float> g_shown_fps{0.0f}, g_shown_ms{0.0f}, g_shown_worst{0.0f};

void CountFrame(Clock::time_point now, double frame_ms) {
  Counter &c = g_counter;
  if (!c.init) {
    c.init = true;
    c.start = now;
    return;
  }
  ++c.frames;
  c.worst = std::max(c.worst, frame_ms);
  const double secs = std::chrono::duration<double>(now - c.start).count();
  if (secs < 0.5)
    return;
  double average = secs * 1000.0 / double(c.frames);
  if (uint64_t images = 0, since = 0; me2nx::pacing::OnScreen(images, since)) {
    if (c.images && images > c.images && since > c.since)
      average = double(since - c.since) / 1e6 / double(images - c.images);
    c.images = images;
    c.since = since;
  }
  g_shown_fps.store(float(1000.0 / average), std::memory_order_relaxed);
  g_shown_ms.store(float(average), std::memory_order_relaxed);
  g_shown_worst.store(float(c.worst), std::memory_order_relaxed);
  c.start = now;
  c.frames = 0;
  c.worst = 0.0;
}

// ME2-NX (2027-01-01): the clock, ran, waited for locks, for events, asleep [RexSwitchPerfWatched]; what is left of the clock the
// thread was ready and had no core: something before it in the queue ran there.
std::string Watched(const double ms[5], double scale) {
  return fmt::format("ran {:.1f}, waited for locks {:.1f}, for events {:.1f}, slept {:.1f}, ready without a core {:.1f}",
                     ms[1] * scale, ms[2] * scale, ms[3] * scale, ms[4] * scale,
                     std::max(0.0, ms[0] - ms[1] - ms[2] - ms[3] - ms[4]) * scale);
}

void OnFrame(double work_ms, double sleep_ms) {
  static const int32_t spike_ms = REXCVAR_GET(me2nx_diag_spike_ms);
  State &s = g_state;
  const auto now = Clock::now();
  CountFrame(now, work_ms + sleep_ms);  // the whole frame, the pacing's sleep included
  me2nx::captures::FrameWork(work_ms);
#if REX_PLATFORM_SWITCH
  // Both asked every time: they count from the call before. (The pacing's sleep is one of the waits.)
  double drawing = 0.0, renderer = 0.0;
  const bool known = RexSwitchPerfBusy(1, &drawing);
  if (RexSwitchPerfBusy(2, &renderer) && known) me2nx::overload::Frame(std::max(drawing, renderer));
#endif
  const Io io = ReadIo();
  // ME1-NX (2026-12-30): the renderer's work since the previous Swap, and the threads that were busy.
  const auto shaders = banjo::renut_gpu::deko3d::ShaderReadTotals();
  const auto builds = renut::gpu::RenderThreadBuildTotals();
  char threads[320] = "";
  double watched[2][5] = {};
#if REX_PLATFORM_SWITCH
  static const bool spike_threads = REXCVAR_GET(me2nx_diag_spike_threads);
  ++s.on_core[RexSwitchCurrentCore() & 3];
  if (spike_threads || me2nx::logging::On()) {
    RexSwitchPerfThreadsSince(spike_ms > 0 && work_ms >= double(spike_ms) ? threads : nullptr, sizeof(threads), 2.0);
    for (int t = 0; t < 2; ++t)
      if (RexSwitchPerfWatched(t, watched[t]))
        for (int i = 0; i < 5; ++i) s.watched[t][i] += watched[t][i];
  }
#endif
  if (!s.init) {
    s.init = true;
    s.window_start = now;
    s.w_io = io;
  } else {
    ++s.frames;
    s.work_sum += work_ms;
    s.worst = std::max(s.worst, work_ms);
    s.over34 += work_ms > 34.0;
    s.over50 += work_ms > 50.0;
    s.over67 += work_ms > 67.0;
    s.over100 += work_ms > 100.0;
    s.over250 += work_ms > 250.0;
    if (spike_ms > 0 && work_ms >= double(spike_ms)) {
#if REX_PLATFORM_SWITCH
      // The frame's work: from the previous release to this Swap's arrival (the pacing's sleep after it left out).
      const uint64_t freq = armGetSystemTickFreq(), now_tick = armGetSystemTick();
      const uint64_t end = now_tick - uint64_t(sleep_ms * double(freq) / 1000.0);
      const uint64_t length = uint64_t(work_ms * double(freq) / 1000.0);
      RexSwitchPerfHitch(end > length ? end - length : 0, end);
#endif
      // At most 30 lines a 10 s window (a loading screen would flood the log otherwise).
      if (s.spikes < 30) {
        std::string before;
        for (double r : s.recent)
          if (r > 0.0)
            before += fmt::format(" {:.0f}", r);
        REXLOG_INFO("[spike] frame {}: {:.1f} ms Swap to Swap (paced {:.1f}; frames before:{}); since the previous "
                    "Swap: file reads {} ({:.1f} KB, {:.1f} ms inside the SD calls, all threads), opens {} ({:.1f} ms); "
                    "shaders unpacked {}, compiled {}; pipelines built by the render thread {} ({:.1f} ms); GPU {:.1f} "
                    "ms; busy threads (ms):{}; the main thread {}; the drawing thread {}",
                    g_sa2_game_frames.load(std::memory_order_relaxed), work_ms, sleep_ms, before,
                    io.reads - s.io.reads, double(io.bytes - s.io.bytes) / 1024.0,
                    double(io.us_reads - s.io.us_reads) / 1000.0, io.opens - s.io.opens,
                    double(io.us_opens - s.io.us_opens) / 1000.0, shaders.unpacked - s.shaders.unpacked,
                    shaders.compiled - s.shaders.compiled, builds.count - s.builds.count,
                    double(builds.ns - s.builds.ns) / 1e6, banjo::renut_gpu::QuickGpuFrameMs(), threads,
                    Watched(watched[0], 1.0), Watched(watched[1], 1.0));
      } else {
        ++s.spikes_dropped;
      }
      ++s.spikes;
    }
  }
  for (int i = 5; i > 0; --i)
    s.recent[i] = s.recent[i - 1];
  s.recent[0] = work_ms;
  s.io = io;
  s.shaders = shaders;
  s.builds = builds;

  if (now - s.window_start < std::chrono::seconds(10))
    return;
  const double secs = std::chrono::duration<double>(now - s.window_start).count();
  REXLOG_INFO("[frames] {:.1f} s: {} frames, {:.2f} ms a frame Swap to Swap; over 34 ms {}, over 50 ms {}, over 67 ms "
              "{}, over 100 ms {}, over 250 ms {}, worst {:.1f} ms; {} spike lines ({} not logged, me2nx_diag_spike_ms "
              "{}); file reads {} ({:.1f} MB, {:.1f} ms inside the SD calls), opens {} ({:.1f} ms)",
              secs, s.frames, s.frames ? s.work_sum / double(s.frames) : 0.0, s.over34, s.over50, s.over67,
              s.over100, s.over250, s.worst, s.spikes - s.spikes_dropped, s.spikes_dropped, spike_ms,
              io.reads - s.w_io.reads, double(io.bytes - s.w_io.bytes) / 1048576.0,
              double(io.us_reads - s.w_io.us_reads) / 1000.0, io.opens - s.w_io.opens,
              double(io.us_opens - s.w_io.us_opens) / 1000.0);
  if (s.frames && s.watched[1][0] > 0.0)
    REXLOG_INFO("[threads] a frame (ms): the main thread {}; the drawing thread {}; it was on core 0 1 2 3 at {} {} {} {} Swaps",
                Watched(s.watched[0], 1.0 / s.frames), Watched(s.watched[1], 1.0 / s.frames), s.on_core[0], s.on_core[1],
                s.on_core[2], s.on_core[3]);
  std::fill(std::begin(s.on_core), std::end(s.on_core), 0u);
  std::fill(&s.watched[0][0], &s.watched[0][0] + 10, 0.0);
  s.window_start = now;
  s.w_io = io;
  s.frames = s.over34 = s.over50 = s.over67 = s.over100 = s.over250 = s.spikes = s.spikes_dropped = 0;
  s.worst = s.work_sum = 0.0;
}

// Registered before main: g_frame_observer is constant-initialised (an atomic of a function pointer).
struct RegisterObserver {
  RegisterObserver() { sa2::renut::g_frame_observer.store(&OnFrame, std::memory_order_relaxed); }
} g_register_observer;

}  // namespace

namespace me2nx::frames {
Summary Latest() {
  return {g_shown_fps.load(std::memory_order_relaxed), g_shown_ms.load(std::memory_order_relaxed),
          g_shown_worst.load(std::memory_order_relaxed)};
}
}  // namespace me2nx::frames
