// ME1-NX (2026-12-30): real occlusion queries for Mass Effect's occlusion culling (Unreal Engine 3) on Renut's
// renderer. DAO-NX's and DAO2-NX's (from the core of Lazarus's app/me2_src/me2_occlusion.cpp, GPL-3.0 as the rest of
// this tree): host queries around the draws of an open guest query, the guest query answered from their results.
//
// WHAT MASS EFFECT 2 DOES (default.xex, from its code)
//   IDirect3DQuery9::Issue = sub_82A80318(query, flags): flags bit 1 = D3DISSUE_BEGIN, bit 0 = D3DISSUE_END. Query: +0
//   device, +4 type (9 = occlusion), +20 the fence, +24.. the counters, +148 how many.
//   GetData = sub_82A805A0(query, pData): the linker dropped the size and the flags, the same in every call. Its one
//   caller is the engine's read sub_827CEEA0(query, pData, wait): again and again while it answers S_FALSE, if `wait`,
//   up to 100,000 times; then the count divided by the MSAA samples of a pixel. Readers: sub_82697138 (an object of the
//   scene, its component at +8 of the second argument), sub_82696C08 (the lens flares' lights), sub_826974A8 and
//   sub_826A83C8 (shadows) and sub_82748C08 (a primitive's screen percentage, the only one that may not wait).
//
// The runs named below are DAO-NX's and DAO2-NX's: the measurements behind this design.
// WHY
//   Renut's renderer never runs the guest's command buffers, so nothing wrote the counts: DAO polled forever (run 11),
//   and since phase 6 every occlusion query was answered "visible" (resource.cpp). Run 27 (2026-12-29, Korcari Wilds,
//   handheld 1224 / 460 MHz) answered them all hidden every other 4 s instead: 1,500-1,970 draws a frame fell to
//   430-510, the GPU's time a frame from 42-46 ms to 25-27 ms and the render thread's from 15-18 ms to 7 ms. Real
//   answers hide only what is behind something, as on the console.
//
// HOW
//   Issue (the game thread) queues BEGIN / END to Renut's render thread in draw order. While a query is open each guest
//   draw the render thread records gets a host occlusion query of its own around it (deko3d SamplesPassed counter
//   reports, plume's occlusion pool), taken from one ring of kPoolSize; the guest query's count is the sum of its draws.
//   GetData answers from the host results when the GPU has written them:
//   - a reader that does not wait (wait byte 0) gets S_FALSE ("no result yet") while they are not written, as on the
//     console, so the game keeps what it knew and asks again; after me2nx_occlusion_async_ms without any result for that
//     query it gets "visible";
//   - a reader that waits (wait byte 1, or GetData from anywhere else) of a query from an earlier frame waits up to
//     me2nx_occlusion_wait_us for the GPU; a query of the frame the game is building now cannot be on the GPU yet and is
//     answered "visible" at once, as is everything that cannot be answered (no host draw, a broken issue).
//   "Visible" can only cost a draw, never lose an object.
//   DA2-NX (2026-12-29, run 2): in Dragon Age II a reader that passes wait 0 loops by itself until it has the answer, on
//   queries of the frame being built. Those reach the GPU at the frame's end, so each held the game until
//   me2nx_occlusion_async_ms was over: ~12 a frame, 10,000 reads, character creation at 1 fps. A second read of the same
//   issue in the same game frame is therefore answered as a waiting reader's (this frame's query: visible at once).
//   Run 28 (2026-12-29): every reader waits (wait byte 1) and reads the previous frame's issue; 95-98 % were ready, but
//   the late ones waited the whole me2nx_occlusion_wait_us each: up to 3.7 s of the game thread's time in 10 s (~14 ms a
//   frame). Now a late read whose query the GPU last found visible is answered visible at once (Lazarus's
//   me2_occlusion_nowait_visible: the likely answer, and visible can only cost a draw), and the waits of one game frame
//   together stay under me2nx_occlusion_frame_wait_us; past it a late read is answered visible.
//   Run 29 (2026-12-29): that "last found visible" was only ever updated by a result ready when read, and a query the
//   GPU had once found visible was then never waited for again, so it stayed visible: the GPU answered 3-40 of 50-106
//   reads a frame (run 28: 139 of 146) and the culling was mostly gone. Now each query also keeps its issue before the
//   latest (two frames back, most often written by then), and a late read first takes the GPU's answer from it: visible
//   there = visible now, at once; hidden there = wait for the newer answer within the frame's budget, and past the
//   budget answer hidden (me2nx_occlusion_stale_hidden): the GPU's answer of one frame earlier than the console's.
//   banjo_renut_ab_target 19 (the options menu's "Culling" test): every other 4 s every query answered visible (the
//   behaviour before), the "[renut A/B]" line compares the halves.
//   ME1-NX (2026-12-31): two readers use the count itself, not only whether it is 0: the lens flares (me2nx_flare_counts.h;
//   here the read inside sub_82696C08). They never get the "visible" answer. And the engine's read divides by the samples
//   of a pixel (2: the console draws with 2x MSAA), which this renderer draws once: the count is multiplied by them, or
//   every flare would have half its strength and an object of one pixel none.
//   ME1-NX (2026-12-31): the engine takes its queries from a pool and asks for up to eight hidden objects with one, so what
//   a query found before says nothing about the object it is used for now. For the objects of the scene the reader therefore
//   says which one it asks about (here the hook of sub_82697138), and a late answer comes from that object's own history
//   (me2nx_occlusion_history.h): visible before = visible at once, hidden for ten answers = still hidden at once, else the
//   wait. Without it the slow frames at the first view over the Citadel drew ~250 objects of ~600 that were behind
//   something. And when every wait of the frame before ran out, the GPU is a whole frame behind: one short try, not 3 ms.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap
#include "me2nx_flare_counts.h"
#include "me2nx_occlusion_history.h"
#include "me2nx_skeletons.h"
#include "me2nx_umbra_history.h"

REXCVAR_DEFINE_BOOL(me2nx_occlusion_queries, true, "ME2/Renderer",
                    "Real occlusion queries for the game's occlusion culling (host queries around the query's draws); off = "
                    "every occlusion query answers visible, as before gpu-occlusion")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(me2nx_occlusion_wait_us, 2000, "ME2/Renderer",
                     "How long a waiting reader waits for the GPU result of an earlier frame's occlusion query before "
                     "it answers visible (us)")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(me2nx_occlusion_frame_wait_us, 3000, "ME2/Renderer",
                     "All waits for late occlusion results in one game frame together stay under this (us); past it a "
                     "late read answers visible")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// Round 30 (2026-12-29): on, objects blinked (up to 88 older "hidden" answers a frame); the user, with it off in
// me2.toml: "That change you made stopped the blinking". Off by default since.
REXCVAR_DEFINE_BOOL(me2nx_occlusion_stale_hidden, false, "ME2/Renderer",
                    "A late read whose query the GPU found hidden one issue earlier, when the frame's waits are used "
                    "up, answers hidden (that older answer) instead of visible (objects blink: off)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_occlusion_steady_hidden, true, "ME2/Renderer",
                    "A late read for an object the GPU found hidden ten times in a row answers hidden at once")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_occlusion_async, true, "ME2/Renderer",
                    "A reader that does not wait gets 'no result yet' (S_FALSE) while its query's GPU result is not "
                    "written, as on the console; off: 'visible' at once")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_umbra_history, true, "ME2/Renderer",
                    "A late answer to one of Umbra's questions: hidden when its objects were hidden in the last frames, "
                    "instead of visible (me2nx_umbra_history.h); and no sleep while Umbra waits for answers")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(me2nx_occlusion_async_ms, 100, "ME2/Renderer",
                     "After this long without a result for a query, a reader that does not wait gets 'visible' (ms)")
    .range(0, 5000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {
using namespace renut::gpu;

constexpr uint32_t kPoolSize = 1u << 16;  // host queries, one a draw inside a guest query; reused after a wrap
constexpr uint32_t kRecords = 1u << 14;   // guest query issues kept for GetData
constexpr uint32_t kVisible = 0x100000u;  // the count answered "visible" (Lazarus's kVisible)
constexpr uint32_t kOpen = 0, kClosed = 1, kBroken = 2;

uint32_t LoadBE(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}
int64_t NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// One issue (BEGIN..END) of a guest query. Written by the render thread, read by GetData.
struct Record {
  std::atomic<uint64_t> seq{0};
  std::atomic<uint32_t> first{0}, count{0};
  std::atomic<uint32_t> state{kOpen};
  std::atomic<uint64_t> frame{0};  // g_sa2_game_frames at BEGIN
  std::atomic<float> scale{1.0f};  // the scene's resolution scale when it was drawn (dynamic resolution changes it)
};
Record g_records[kRecords];

std::atomic<int> g_enabled{-1};
std::atomic<uint64_t> g_seq{0};
std::atomic<plume::RenderQueryPool*> g_pool{nullptr};

// The game's side: the latest issue of each guest query and how long it has had no result. A table by query address
// (open addressing, never removed: the game's query objects are pooled) read and written without a lock; the maps
// under g_map_mutex only when the table is full.
struct QuerySlot {
  std::atomic<uint32_t> query{0};
  std::atomic<uint64_t> latest{0};
  std::atomic<uint64_t> previous{0};           // the issue before latest (two frames back when read)
  std::atomic<int64_t> no_result_since_us{0};  // the first "no result yet" since its last answer (0 = none)
  std::atomic<int8_t> last{-1};                // the GPU's last answer for it: 1 visible, 0 hidden, -1 none yet
  std::atomic<uint64_t> asked_seq{0};          // the issue and the game frame of the last "no result yet"
  std::atomic<uint64_t> asked_frame{0};
};
constexpr uint32_t kQuerySlots = 1u << 14;
constexpr uint32_t kQueryProbes = 64;
QuerySlot g_query_slots[kQuerySlots];
std::mutex g_map_mutex;
std::unordered_map<uint32_t, uint64_t> g_latest;
std::unordered_map<uint32_t, int64_t> g_no_result_since;
std::atomic<bool> g_map_used{false};

QuerySlot* FindQuerySlot(uint32_t query, bool insert) {
  if (!query)
    return nullptr;
  const uint32_t h = ((query >> 2) * 2654435761u) >> (32 - 14);
  for (uint32_t i = 0; i < kQueryProbes; ++i) {
    QuerySlot& s = g_query_slots[(h + i) & (kQuerySlots - 1)];
    uint32_t q = s.query.load(std::memory_order_acquire);
    if (q == query)
      return &s;
    if (q == 0) {
      if (!insert)
        return nullptr;
      if (s.query.compare_exchange_strong(q, query, std::memory_order_acq_rel) || q == query)
        return &s;
    }
  }
  return nullptr;
}

uint64_t LatestIssue(uint32_t query) {
  if (const QuerySlot* s = FindQuerySlot(query, false))
    return s->latest.load(std::memory_order_acquire);
  if (!g_map_used.load(std::memory_order_acquire))
    return 0;
  std::lock_guard<std::mutex> lock(g_map_mutex);
  const auto it = g_latest.find(query);
  return it != g_latest.end() ? it->second : 0;
}

void SetLatestIssue(uint32_t query, uint64_t seq) {
  if (QuerySlot* slot = FindQuerySlot(query, true)) {
    slot->previous.store(slot->latest.load(std::memory_order_acquire), std::memory_order_release);
    slot->latest.store(seq, std::memory_order_release);
    return;
  }
  std::lock_guard<std::mutex> lock(g_map_mutex);
  g_map_used.store(true, std::memory_order_release);
  g_latest[query] = seq;
}

// "No result yet" bookkeeping of a query (the non-waiting readers): when the run of them began, 0 = none.
int64_t NoResultSince(uint32_t query, int64_t now_us) {
  if (QuerySlot* s = FindQuerySlot(query, true)) {
    int64_t since = s->no_result_since_us.load(std::memory_order_relaxed);
    if (since == 0 && !s->no_result_since_us.compare_exchange_strong(since, now_us))
      return since;
    return since ? since : now_us;
  }
  std::lock_guard<std::mutex> lock(g_map_mutex);
  g_map_used.store(true, std::memory_order_release);
  int64_t& since = g_no_result_since[query];
  if (!since)
    since = now_us;
  return since;
}
void ClearNoResult(uint32_t query) {
  if (QuerySlot* s = FindQuerySlot(query, false)) {
    s->no_result_since_us.store(0, std::memory_order_relaxed);
    return;
  }
  if (!g_map_used.load(std::memory_order_acquire))
    return;
  std::lock_guard<std::mutex> lock(g_map_mutex);
  g_no_result_since.erase(query);
}

// A reader that does not wait has had "no result yet" for this issue in this game frame before: it loops until it gets
// an answer (Dragon Age II), so it is a waiting reader. False the first time.
bool AsksAgain(uint32_t query, uint64_t seq, uint64_t frame) {
  QuerySlot* s = FindQuerySlot(query, true);
  if (!s)
    return true;  // the table is full: never let a loop run
  const bool again = s->asked_seq.exchange(seq, std::memory_order_relaxed) == seq;
  return s->asked_frame.exchange(frame, std::memory_order_relaxed) == frame && again;
}

// Render thread only (its queue items and the draws, State().mutex held).
struct RenderSide {
  std::unique_ptr<plume::RenderQueryPool> pool;
  bool pool_failed = false;
  uint32_t next = 0;
  uint64_t open_seq = 0;  // 0 = none
  uint32_t open_first = 0, open_count = 0;
  bool open_broken = false;
} g_rs;

// Stats (the 10 s report). Readers: 0 does not wait, 1 waits, 2 GetData from elsewhere.
enum Outcome : int {
  kGpuVisible,    // the GPU's count, not 0
  kGpuHidden,     // the GPU's count, 0: the object is culled
  kNoResultYet,   // S_FALSE to a reader that does not wait
  kLateVisible,   // not on the GPU yet (a query of this frame) or waited out: visible
  kLateWasVisible,  // late, and the GPU last found it visible: visible at once, no wait
  kLateNoBudget,  // late, the frame's waits used up: visible at once
  kStaleHidden,   // late, the frame's waits used up (or waited out), the GPU found it hidden one issue earlier: hidden
  kSteadyHidden,  // late, the object was hidden the last ten times: hidden at once, no wait
  kGaveUp,        // no result for me2nx_occlusion_async_ms: visible
  kNoDraws,       // the issue had no host draw: visible
  kUnanswerable,  // unknown query, broken issue, no pool: visible
  kAbOff,         // banjo_renut_ab_target 19's off half: visible
  kOutcomes
};
constexpr const char* kOutcomeNames[kOutcomes] = {
    "GPU visible", "GPU hidden", "no result yet", "late (visible)", "late, was visible (no wait)",
    "late, frame's waits used up (visible)",
    "late, hidden one issue earlier (no budget left: hidden)", "late, hidden for long (hidden, no wait)", "gave up (visible)", "no host draw", "unanswerable", "A/B off"};
std::atomic<uint64_t> st_reads[3][kOutcomes];
std::atomic<uint64_t> st_begun{0}, st_host_draws{0}, st_ready_age[4], st_late_age[4], st_waits{0}, st_wait_us{0},
    st_recording{0}, st_asked_again{0};
std::atomic<uint64_t> st_frames_seen{0};
std::atomic<uint64_t> st_earlier[3];  // a late read's issue before: 0 ready, 1 not ready, 2 none / gone
std::atomic<uint64_t> st_flares[3];   // the lens flares' counts: 0 the GPU's, 1 its last one (late), 2 none yet (dark)

// The game frame whose waits g_budget_spent_us adds up (me2nx_occlusion_frame_wait_us).
std::atomic<uint64_t> g_budget_frame{0};
std::atomic<int64_t> g_budget_spent_us{0};
// Of that frame's waits, those that brought the answer and those that ran out; and whether the next ones are short.
std::atomic<uint32_t> g_waits_good{0}, g_waits_bad{0};
std::atomic<bool> g_waits_short{false};
constexpr int64_t kShortWaitUs = 500;

me2nx::OcclusionHistory g_history;  // the scene's objects; UE3's rendering thread only

me2nx::UmbraHistory g_umbra;                                       // UE3's rendering thread only
thread_local const me2nx::UmbraHistory::Question* t_umbra = nullptr;  // Umbra's question of the read that runs now
thread_local uint32_t t_in_umbra = 0;                              // inside Umbra's walk through the scene
std::atomic<uint64_t> st_umbra_cuts{0}, st_umbra_naps{0};          // camera jumps; sleeps left out
std::atomic<uint64_t> st_umbra_told[5];     // late answers written into its memory, by UmbraHistory::Now; 4: the object was gone
std::atomic<uint64_t> st_umbra_found[3];    // its own counts: objects drawn, questions answered hidden, questions asked

thread_local uint32_t t_object = 0;    // the object (its component) the waiting read asks about, 0 = not said
thread_local uint32_t t_flares = 0;    // the view whose lens flares' lights are read, 0 = none
thread_local int t_wait = -1;  // around the GetData of the engine's read sub_827CEEA0: whether it waits; -1 elsewhere

bool Enabled() {
  int e = g_enabled.load(std::memory_order_relaxed);
  if (e < 0) {
    e = REXCVAR_GET(me2nx_occlusion_queries) ? 1 : 0;
    g_enabled.store(e, std::memory_order_relaxed);
    REXLOG_INFO("[occlusion] real occlusion queries {} (me2nx_occlusion_wait_us {}, me2nx_occlusion_frame_wait_us {}, "
                "me2nx_occlusion_stale_hidden {}, me2nx_occlusion_async {}, me2nx_occlusion_async_ms {})",
                e ? "on" : "OFF: every query answered visible", REXCVAR_GET(me2nx_occlusion_wait_us),
                REXCVAR_GET(me2nx_occlusion_frame_wait_us), REXCVAR_GET(me2nx_occlusion_stale_hidden),
                REXCVAR_GET(me2nx_occlusion_async), REXCVAR_GET(me2nx_occlusion_async_ms));
  }
  return e != 0;
}

void CloseOpenLocked(bool broken) {
  if (!g_rs.open_seq)
    return;
  Record& r = g_records[g_rs.open_seq & (kRecords - 1)];
  if (r.seq.load(std::memory_order_relaxed) == g_rs.open_seq) {
    r.first.store(g_rs.open_first, std::memory_order_relaxed);
    r.count.store(g_rs.open_count, std::memory_order_relaxed);
    r.scale.store(float(ResolutionScale().Factor()), std::memory_order_relaxed);
    r.state.store(broken || g_rs.open_broken ? kBroken : kClosed, std::memory_order_release);
  }
  g_rs.open_seq = 0;
}

void BeginLocked(uint64_t seq) {
  CloseOpenLocked(true);  // a BEGIN without END before it: that one is not answered from the GPU
  if (!g_rs.pool && !g_rs.pool_failed) {
    plume::RenderDevice* device = State().device.get();
    g_rs.pool = device ? device->createOcclusionQueryPool(kPoolSize) : nullptr;
    g_rs.pool_failed = !g_rs.pool;
    g_pool.store(g_rs.pool.get(), std::memory_order_release);
    REXLOG_INFO("[occlusion] host occlusion query pool: {}", g_rs.pool ? "created" : "NOT available (all visible)");
  }
  g_rs.open_seq = seq;
  g_rs.open_first = g_rs.next;
  g_rs.open_count = 0;
  g_rs.open_broken = !g_rs.pool;
}

void EndLocked(uint64_t seq) {
  if (g_rs.open_seq == seq)
    CloseOpenLocked(false);
}

uint32_t BeforeDraw(plume::RenderCommandList* cmd) {
  if (!g_rs.open_seq || !g_rs.pool || g_rs.open_broken)
    return UINT32_MAX;
  uint32_t index = g_rs.next;
  if (index >= kPoolSize) {
    index = 0;
    if (g_rs.open_count)  // the issue's queries must be contiguous
      g_rs.open_broken = true;
    else
      g_rs.open_first = 0;
    if (g_rs.open_broken)
      return UINT32_MAX;
  }
  g_rs.next = index + 1;
  g_rs.pool->resetOcclusion(index, 1);
  cmd->beginOcclusionQuery(g_rs.pool.get(), index);
  ++g_rs.open_count;
  st_host_draws.fetch_add(1, std::memory_order_relaxed);
  return index;
}

void AfterDraw(plume::RenderCommandList* cmd, uint32_t index) {
  cmd->endOcclusionQuery(g_rs.pool.get(), index);
}

// A host sample count as the guest's: the scene renders below the guest's 720p (2/3 at 480p, 3/4 at 540p), so the
// count is scaled by 1 / scale squared. Never 0 for a non-zero count (visible stays visible).
uint32_t GuestCount(uint64_t host_samples, double f) {
  if (!host_samples)
    return 0;
  const double k = f > 0.0 ? 1.0 / (f * f) : 1.0;
  return uint32_t(std::clamp(std::round(double(host_samples) * k), 1.0, double(0x7FFFFFFFu)));
}

// The GPU's answer for an earlier issue: 1 visible, 0 hidden, -1 not written yet or gone.
int EarlierAnswer(uint64_t seq) {
  Record& r = g_records[seq & (kRecords - 1)];
  plume::RenderQueryPool* pool = g_pool.load(std::memory_order_acquire);
  const uint32_t count = r.count.load(std::memory_order_relaxed), first = r.first.load(std::memory_order_relaxed);
  if (!seq || !pool || r.seq.load(std::memory_order_acquire) != seq ||
      r.state.load(std::memory_order_acquire) != kClosed || count == 0) {
    st_earlier[2].fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  uint64_t samples[64], sum = 0;
  bool ready = true;
  for (uint32_t done = 0; ready && done < count;) {
    const uint32_t n = std::min<uint32_t>(count - done, 64);
    ready = pool->occlusionResults(first + done, n, samples);
    for (uint32_t i = 0; ready && i < n; ++i)
      sum += samples[i];
    done += n;
  }
  if (!ready || r.seq.load(std::memory_order_acquire) != seq) {
    st_earlier[ready ? 2 : 1].fetch_add(1, std::memory_order_relaxed);
    return -1;
  }
  st_earlier[0].fetch_add(1, std::memory_order_relaxed);
  return sum ? 1 : 0;
}

// A late read's query: the GPU's answer for its issue before `latest` into slot->last, when that one is written.
void RefreshFromEarlier(QuerySlot* slot, uint64_t latest) {
  const uint64_t seq = slot->previous.load(std::memory_order_acquire);
  if (const int answer = EarlierAnswer(seq < latest ? seq : 0); answer >= 0)
    slot->last.store(int8_t(answer), std::memory_order_relaxed);
}

void CountRead(int reader, Outcome outcome) {
  st_reads[reader][outcome].fetch_add(1, std::memory_order_relaxed);
}

struct Reply {
  uint32_t count = kVisible;
  bool no_result = false;  // S_FALSE, nothing written
  bool measured = false;   // the GPU's own count
};

Reply Answer(uint32_t query) {
  const int wait = t_wait;
  const int reader = wait < 0 ? 2 : wait;
  if (banjo::renut_gpu::Me2nxOcclusionAbOff()) {
    CountRead(reader, kAbOff);
    return {};
  }
  const uint64_t seq = LatestIssue(query);
  Record& r = g_records[seq & (kRecords - 1)];
  if (!seq || r.seq.load(std::memory_order_acquire) != seq) {
    CountRead(reader, kUnanswerable);
    return {};
  }
  static const int32_t wait_us = REXCVAR_GET(me2nx_occlusion_wait_us);
  static const bool async = REXCVAR_GET(me2nx_occlusion_async);
  static const int64_t async_us = int64_t(REXCVAR_GET(me2nx_occlusion_async_ms)) * 1000;
  static const bool stale_hidden = REXCVAR_GET(me2nx_occlusion_stale_hidden);
  static const bool steady_hidden = REXCVAR_GET(me2nx_occlusion_steady_hidden);
  const uint32_t object = steady_hidden && wait == 1 ? t_object : 0;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const uint64_t issued = r.frame.load(std::memory_order_relaxed);
  const uint64_t age = frame > issued ? frame - issued : 0;
  const uint32_t age_slot = uint32_t(std::min<uint64_t>(age, 3));
  std::chrono::steady_clock::time_point start{};
  bool waiting = false;
  bool may_ask_later = wait == 0 && async;
  int64_t budget_us = 0;  // this read's wait: me2nx_occlusion_wait_us or what is left of the frame's
  int8_t last = -1;       // the GPU's last answer for this query, refreshed before the first wait
  uint64_t samples[64];
  for (;;) {
    const uint32_t state = r.state.load(std::memory_order_acquire);
    if (state == kBroken) {
      CountRead(reader, kUnanswerable);
      return {};
    }
    if (state == kClosed) {
      const uint32_t first = r.first.load(std::memory_order_relaxed), count = r.count.load(std::memory_order_relaxed);
      if (count == 0) {
        CountRead(reader, kNoDraws);
        return {};
      }
      plume::RenderQueryPool* pool = g_pool.load(std::memory_order_acquire);
      if (!pool) {
        CountRead(reader, kUnanswerable);
        return {};
      }
      uint64_t sum = 0;
      bool ready = true;
      for (uint32_t done = 0; ready && done < count;) {
        const uint32_t n = std::min<uint32_t>(count - done, 64);
        ready = pool->occlusionResults(first + done, n, samples);
        for (uint32_t i = 0; ready && i < n; ++i)
          sum += samples[i];
        done += n;
      }
      // The record may have been reused while reading (a ring wrap): then not trusted.
      if (ready && r.seq.load(std::memory_order_acquire) == seq) {
        st_ready_age[age_slot].fetch_add(1, std::memory_order_relaxed);
        if (waiting) {
          const uint64_t waited = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                               std::chrono::steady_clock::now() - start).count());
          st_waits.fetch_add(1, std::memory_order_relaxed);
          st_wait_us.fetch_add(waited, std::memory_order_relaxed);
          g_budget_spent_us.fetch_add(int64_t(waited), std::memory_order_relaxed);
          g_waits_good.fetch_add(1, std::memory_order_relaxed);
        }
        if (object)
          g_history.Answered(object, frame, seq, sum != 0, EarlierAnswer);
        if (t_umbra)
          g_umbra.Answered(*t_umbra, issued, seq, sum != 0);
        if (wait == 0)
          ClearNoResult(query);
        if (QuerySlot* slot = FindQuerySlot(query, false))
          slot->last.store(sum ? 1 : 0, std::memory_order_relaxed);
        CountRead(reader, sum ? kGpuVisible : kGpuHidden);
        return {GuestCount(sum, double(r.scale.load(std::memory_order_relaxed))), false, true};
      }
    }
    // Not written yet. Umbra asks when it has nothing else to do: hidden, when all of the question's objects were. Otherwise
    // as any reader: "no result yet" once (Umbra then draws the colour of what it has found so far), and then visible. The
    // answer itself goes into Umbra's memory a frame later (sub_82DE8DF8).
    if (t_umbra && t_umbra->count) {
      g_umbra.Late(*t_umbra, issued, seq);
      bool hidden = true;
      for (uint32_t i = 0; hidden && i < t_umbra->count; ++i)
        hidden = g_umbra.Hidden(t_umbra->object[i].id, frame);
      if (hidden) {
        ClearNoResult(query);
        st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
        CountRead(reader, kSteadyHidden);
        return {0, false};
      }
    }
    if (may_ask_later && AsksAgain(query, seq, frame)) {
      may_ask_later = false;
      ClearNoResult(query);
      st_asked_again.fetch_add(1, std::memory_order_relaxed);
    }
    if (may_ask_later) {
      const int64_t now_us = NowUs();
      if (now_us - NoResultSince(query, now_us) > async_us) {
        ClearNoResult(query);
        st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
        CountRead(reader, kGaveUp);
        return {};
      }
      CountRead(reader, kNoResultYet);
      return {0, true};
    }
    if (age == 0 || wait_us <= 0) {
      st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
      CountRead(reader, kLateVisible);
      return {};
    }
    const auto now = std::chrono::steady_clock::now();
    if (!waiting) {
      // Before the first wait: the GPU's last answer for this query (its issue before this one, when written) visible:
      // visible now (it most likely still is).
      if (object) {
        const auto known = g_history.Late(object, frame, seq, EarlierAnswer);
        if (known == me2nx::OcclusionHistory::Known::kSteadyHidden) {
          st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
          CountRead(reader, kSteadyHidden);
          return {0, false};
        }
        last = known == me2nx::OcclusionHistory::Known::kVisible ? 1 : -1;
      } else if (QuerySlot* slot = FindQuerySlot(query, false)) {
        RefreshFromEarlier(slot, seq);
        last = slot->last.load(std::memory_order_relaxed);
      }
      if (last == 1) {
        st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
        CountRead(reader, kLateWasVisible);
        return {};
      }
      // The frame's waits: what is left of me2nx_occlusion_frame_wait_us.
      static const int64_t frame_budget = REXCVAR_GET(me2nx_occlusion_frame_wait_us);
      if (const uint64_t before = g_budget_frame.load(std::memory_order_relaxed); before != frame) {
        const uint32_t good = g_waits_good.exchange(0, std::memory_order_relaxed);
        const uint32_t bad = g_waits_bad.exchange(0, std::memory_order_relaxed);
        g_waits_short.store(before + 1 == frame && bad && !good, std::memory_order_relaxed);
        g_budget_frame.store(frame, std::memory_order_relaxed);
        g_budget_spent_us.store(0, std::memory_order_relaxed);
      }
      const int64_t whole = g_waits_short.load(std::memory_order_relaxed) ? std::min(frame_budget, kShortWaitUs) : frame_budget;
      budget_us = std::min<int64_t>(wait_us, whole - g_budget_spent_us.load(std::memory_order_relaxed));
      if (budget_us <= 0) {
        st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
        if (last == 0 && stale_hidden) {
          CountRead(reader, kStaleHidden);
          return {0, false};
        }
        CountRead(reader, kLateNoBudget);
        return {};
      }
      waiting = true;
      start = now;
    } else if (now - start > std::chrono::microseconds(budget_us)) {
      g_budget_spent_us.fetch_add(budget_us, std::memory_order_relaxed);
      g_waits_bad.fetch_add(1, std::memory_order_relaxed);
      st_waits.fetch_add(1, std::memory_order_relaxed);
      st_wait_us.fetch_add(uint64_t(budget_us), std::memory_order_relaxed);
      st_late_age[age_slot].fetch_add(1, std::memory_order_relaxed);
      if (last == 0 && stale_hidden) {
        CountRead(reader, kStaleHidden);
        return {0, false};
      }
      CountRead(reader, kLateVisible);
      return {};
    }
    std::this_thread::yield();
  }
}

void Report() {
  static std::atomic<int64_t> last{0};
  const int64_t now = NowUs();
  int64_t prev = last.load(std::memory_order_relaxed);
  if (prev == 0) {
    if (last.compare_exchange_strong(prev, now))
      st_frames_seen.store(g_sa2_game_frames.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return;
  }
  if (now - prev < 10'000'000 || !last.compare_exchange_strong(prev, now))
    return;
  const uint64_t frames_now = g_sa2_game_frames.load(std::memory_order_relaxed);
  const uint64_t frames = std::max<uint64_t>(1, frames_now - st_frames_seen.exchange(frames_now));
  const auto per_frame = [frames](uint64_t n) { return double(n) / double(frames); };
  std::string readers;
  constexpr const char* kReaderNames[3] = {"not waiting", "waiting", "other"};
  uint64_t outcome_total[kOutcomes] = {};
  uint64_t reads = 0;
  for (int reader = 0; reader < 3; ++reader) {
    uint64_t n[kOutcomes], any = 0;
    for (int o = 0; o < kOutcomes; ++o) {
      n[o] = st_reads[reader][o].exchange(0, std::memory_order_relaxed);
      outcome_total[o] += n[o];
      any += n[o];
    }
    reads += any;
    if (!any)
      continue;
    readers += fmt::format(" {} readers {:.1f} a frame (", kReaderNames[reader], per_frame(any));
    bool first = true;
    for (int o = 0; o < kOutcomes; ++o) {
      if (!n[o])
        continue;
      readers += fmt::format("{}{} {:.1f}", first ? "" : ", ", kOutcomeNames[o], per_frame(n[o]));
      first = false;
    }
    readers += ");";
  }
  uint64_t ready[4], late[4];
  for (int i = 0; i < 4; ++i) {
    ready[i] = st_ready_age[i].exchange(0, std::memory_order_relaxed);
    late[i] = st_late_age[i].exchange(0, std::memory_order_relaxed);
  }
  const uint64_t begun = st_begun.exchange(0, std::memory_order_relaxed);
  const uint64_t draws = st_host_draws.exchange(0, std::memory_order_relaxed);
  const uint64_t answered = outcome_total[kGpuVisible] + outcome_total[kGpuHidden];
  REXLOG_INFO("[occlusion] {:.1f} s, {} frames: {:.1f} issues a frame ({:.1f} host draws a frame inside them), {:.1f} "
              "reads a frame; from the GPU {:.1f} visible + {:.1f} hidden a frame ({:.0f} % of the GPU answers hidden);"
              "{} ready by age in frames 0/1/2/3+: {}/{}/{}/{}, not ready {}/{}/{}/{}; late reads' issue before: {} "
              "written, {} not yet, {} none; waited {} times, {:.1f} ms; {:.1f} a frame asked again in the same frame; "
              "{} issues inside a recorded command buffer (not answered from the GPU); lens flares a frame: {:.1f} "
              "measured, {:.1f} late (their last count), {:.1f} not measured yet; Umbra: {} camera jumps, {:.1f} sleeps a "
              "frame left out; a frame it drew {:.1f} objects and asked {:.1f} questions, {:.1f} answered hidden; late answers "
              "written into its memory: {:.1f} visible, {:.1f} hidden, {:.1f} hidden for long, {:.1f} of a visible group, {:.1f} gone",
              double(now - prev) / 1e6, frames, per_frame(begun), per_frame(draws), per_frame(reads),
              per_frame(outcome_total[kGpuVisible]), per_frame(outcome_total[kGpuHidden]),
              answered ? 100.0 * double(outcome_total[kGpuHidden]) / double(answered) : 0.0, readers, ready[0],
              ready[1], ready[2], ready[3], late[0], late[1], late[2], late[3],
              st_earlier[0].exchange(0, std::memory_order_relaxed), st_earlier[1].exchange(0, std::memory_order_relaxed),
              st_earlier[2].exchange(0, std::memory_order_relaxed),
              st_waits.exchange(0, std::memory_order_relaxed),
              double(st_wait_us.exchange(0, std::memory_order_relaxed)) / 1000.0,
              per_frame(st_asked_again.exchange(0, std::memory_order_relaxed)),
              st_recording.exchange(0, std::memory_order_relaxed),
              per_frame(st_flares[0].exchange(0, std::memory_order_relaxed)),
              per_frame(st_flares[1].exchange(0, std::memory_order_relaxed)),
              per_frame(st_flares[2].exchange(0, std::memory_order_relaxed)),
              st_umbra_cuts.exchange(0, std::memory_order_relaxed),
              per_frame(st_umbra_naps.exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_found[0].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_found[2].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_found[1].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_told[0].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_told[1].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_told[2].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_told[3].exchange(0, std::memory_order_relaxed)),
              per_frame(st_umbra_told[4].exchange(0, std::memory_order_relaxed)));
}

bool UmbraHistoryOn() {
  static const bool on = REXCVAR_GET(me2nx_umbra_history);
  return on && Enabled();
}

// Umbra's own variables: the camera it goes through the scene for, its objects, the places of its tree and the places these
// are in (each: +4 the array), and its counts.
constexpr uint32_t kUmbraCamera = 0x833878C8, kUmbraObjects = 0x833860D4, kUmbraPlaces = 0x8338B40C,
                   kUmbraParents = 0x8338B498, kUmbraCounts = 0x83386350;

// What one of Umbra's questions is about. An item: +12 its kind (0 an object, 1 a place of Umbra's tree, 2 a group), +16 the
// object's number, +20 the place (+8 its number) or the group (up to ten items, +40 how many). The numbers change when Umbra
// puts its arrays in order, so what an object is known by is its address.
void ReadUmbraItem(const uint8_t* base, uint32_t item, me2nx::UmbraHistory::Question& out) {
  const auto add = [&](uint32_t one) {
    const uint32_t kind = LoadBE(base, one + 12);
    if (kind > 1)
      return false;
    auto& o = out.object[out.count];
    o.node = kind == 1;
    o.number = LoadBE(base, o.node ? LoadBE(base, one + 20) + 8 : one + 16);
    o.id = o.node ? LoadBE(base, one + 20) : LoadBE(base, LoadBE(base, kUmbraObjects) + o.number * 4);
    return o.id != 0 && ++out.count;
  };
  out.count = 0;
  out.camera = LoadBE(base, kUmbraCamera);
  if (!item)
    return;
  if (LoadBE(base, item + 12) != 2) {
    add(item);
    return;
  }
  const uint32_t group = LoadBE(base, item + 20), count = LoadBE(base, group + 40);
  if (count > me2nx::UmbraHistory::kGroup)
    return;
  for (uint32_t i = 0; i < count; ++i)
    if (const uint32_t one = LoadBE(base, group + i * 4); !one || !add(one)) {
      out.count = 0;
      return;
    }
}

// The answers that came after Umbra had gone on, into what it remembers, before it goes through the scene again.
void TellUmbra(uint8_t* base) {
  const uint32_t camera = LoadBE(base, kUmbraCamera);
  if (!camera)
    return;
  const me2nx::UmbraMemory memory{base, camera, LoadBE(base, kUmbraParents)};
  g_umbra.Resolve(camera, g_sa2_game_frames.load(std::memory_order_relaxed), EarlierAnswer,
                  [&](const me2nx::UmbraHistory::Object& o, me2nx::UmbraHistory::Now now) {
                    const uint32_t count = LoadBE(base, camera + (o.node ? 776 : 764));
                    const bool there = o.number < count &&
                                       LoadBE(base, LoadBE(base, o.node ? kUmbraPlaces : kUmbraObjects) + o.number * 4) == o.id &&
                                       memory.Write(o, now);
                    st_umbra_told[there ? int(now) : 4].fetch_add(1, std::memory_order_relaxed);
                  });
}

// The samples of a pixel the engine's read divides by: its table (4, 2, 2, 2, 1) at the scene's mode (1). The renderer
// draws one.
uint32_t EngineSamples(const uint8_t* base) {
  constexpr uint32_t kMode = 0x8336AFD4, kTable = 0x8336AFEC;
  const uint32_t mode = LoadBE(base, kMode);
  const uint32_t samples = mode < 5 ? LoadBE(base, kTable + mode * 4) : 1;
  return samples >= 1 && samples <= 4 ? samples : 1;
}

// The light whose query this is, in the list of the view (+4: its state; there +56: 12 bytes a light, +4 the light, +8 its
// query). The reader goes through the list from its start, so the search goes on where the last one ended.
uint32_t FlareLight(const uint8_t* base, uint32_t view, uint32_t query) {
  thread_local uint32_t next = 0;
  const uint32_t state = LoadBE(base, view + 4);
  const uint32_t list = LoadBE(base, state + 56), count = LoadBE(base, state + 60);
  if (!list || count > 4096)
    return 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t at = next + i < count ? next + i : (next + i) % count;
    if (LoadBE(base, list + at * 12 + 8) == query) {
      next = at + 1 < count ? at + 1 : 0;
      return LoadBE(base, list + at * 12 + 4);
    }
  }
  return 0;
}

// A flare's count: one the GPU has not given yet is the last one it gave (me2nx_flare_counts.h).
uint32_t FlareCount(const uint8_t* base, uint32_t view, uint32_t query, bool measured, uint32_t count) {
  static std::mutex mutex;
  static me2nx::FlareCounts counts;
  const uint32_t light = FlareLight(base, view, query);
  std::lock_guard<std::mutex> lock(mutex);
  // By the view's state: the view itself is made anew every frame.
  count = counts.Take(LoadBE(base, view + 4), light ? light : query, measured, count,
                      g_sa2_game_frames.load(std::memory_order_relaxed));
  st_flares[measured ? 0 : count ? 1 : 2].fetch_add(1, std::memory_order_relaxed);
  return count;
}

void Install() {
  static const bool installed = [] {
    g_occlusion_before_draw = BeforeDraw;
    g_occlusion_after_draw = AfterDraw;
    return true;
  }();
  (void)installed;
}

}  // namespace

REX_EXTERN(__imp__sub_82A80318);
REX_EXTERN(__imp__sub_82A805A0);
REX_EXTERN(__imp__sub_827CEEA0);
REX_EXTERN(__imp__sub_82697138);
REX_EXTERN(__imp__sub_82696C08);
REX_EXTERN(__imp__sub_8274AF88);
REX_EXTERN(__imp__sub_82DE3AE0);
REX_EXTERN(__imp__sub_82DE8DF8);
REX_EXTERN(__imp__sub_82C39310);

// IDirect3DQuery9::Issue(query, flags) [sub_82A80318]. Its direct callers call it through this hook
// because tools/direct_calls.py sees its address here (post-codegen: python3 tools/direct_calls.py --redo).
BANJO_RENUT_HOOK_RAW(sub_82A80318) {
  const uint32_t query = ctx.r3.u32, flags = ctx.r4.u32;
  if (query && (flags & 3) && LoadBE(base, query + 4) == 9 && Enabled()) {
    Install();
    const uint32_t device = LoadBE(base, query);
    if (device && renut::gpu::IsRecordingCommandBuffer(device)) {
      // Into a command buffer the game records for later: not followed. Its reads answer visible.
      SetLatestIssue(query, 0);
      st_recording.fetch_add(1, std::memory_order_relaxed);
    } else if (device) {
      renut::gpu::FlushDeferredVertices(device);  // a Begin*Vertices draw before the BEGIN / END belongs before it
      if (flags & 2) {
        const uint64_t seq = g_seq.fetch_add(1, std::memory_order_relaxed) + 1;
        Record& r = g_records[seq & (kRecords - 1)];
        r.state.store(kOpen, std::memory_order_relaxed);
        r.count.store(0, std::memory_order_relaxed);
        r.frame.store(g_sa2_game_frames.load(std::memory_order_relaxed), std::memory_order_relaxed);
        r.seq.store(seq, std::memory_order_release);
        SetLatestIssue(query, seq);
        st_begun.fetch_add(1, std::memory_order_relaxed);
        renut::gpu::render_thread::Queue([seq] { BeginLocked(seq); });
      }
      if (flags & 1) {
        if (const uint64_t seq = LatestIssue(query))
          renut::gpu::render_thread::Queue([seq] { EndLocked(seq); });
      }
    }
  }
  __imp__sub_82A80318(ctx, base);
}

// HRESULT IDirect3DQuery9::GetData(D3DQuery*, void* pData) [sub_82A805A0], the size (4) and the flags dropped by the
// linker: for an occlusion query (type word +4 = 9) the count from the host queries (see above), "visible" (a large count)
// when it cannot be had, or S_FALSE with nothing written for a reader that does not wait. Other query types keep
// the game's own GetData.
BANJO_RENUT_HOOK_RAW(sub_82A805A0) {
  const uint32_t query = ctx.r3.u32, out = ctx.r4.u32;
  if (query && LoadBE(base, query + 4) == 9) {
    const Reply reply = Enabled() ? Answer(query) : Reply{};
    if (Enabled())
      Report();
    if (reply.no_result) {
      ctx.r3.u64 = 1;  // S_FALSE: not ready, nothing written
      return;
    }
    uint32_t count = reply.count;
    if (t_flares && Enabled())
      count = FlareCount(base, t_flares, query, reply.measured, count);
    if (out)
      *reinterpret_cast<uint32_t*>(base + out) = __builtin_bswap32(count * (t_wait >= 0 ? EngineSamples(base) : 1));
    ctx.r3.u64 = 0;  // S_OK
    return;
  }
  __imp__sub_82A805A0(ctx, base);
}

// The engine's occlusion result read [sub_827CEEA0(query, pData, wait)] (see above).
BANJO_RENUT_HOOK_RAW(sub_827CEEA0) {
  const int saved = t_wait;
  t_wait = ctx.r5.u32 ? 1 : 0;
  __imp__sub_827CEEA0(ctx, base);
  t_wait = saved;
}

// Whether an object of the scene was visible in the last frame, and the question about it for this one
// [sub_82697138(the view's state, the object: +8 its component, the view)]: for the read inside, which object it is about.
BANJO_RENUT_HOOK_RAW(sub_82697138) {
  const uint32_t view = ctx.r5.u32;
  t_object = LoadBE(base, ctx.r4.u32 + 8);
  // Where the picture is taken from: the one place that is right in a cutscene too (me2nx_skeletons.cpp).
  static uint32_t last_view = 0;
  static uint64_t last_frame = 0;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  if (view != last_view || frame != last_frame) {
    last_view = view, last_frame = frame;
    constexpr uint32_t kViewOrigin = 384;  // FSceneView::ViewOrigin (sub_8269BED8 measures distances from it), + 12: w
    const auto at = [&](uint32_t i) { return std::bit_cast<float>(LoadBE(base, view + kViewOrigin + i * 4)); };
    if (at(3) > 0.0f)  // a perspective view: a point, not a direction
      me2nx::skeletons::SeenFrom(at(0), at(1), at(2), frame);
  }
  __imp__sub_82697138(ctx, base);
  t_object = 0;
}

// How much of each lamp is visible, for its lens flare [sub_82696C08(view)]: the counts of the lights in the list of the
// view's state into the view's table (+956). The game does this again after each object of the scene, always with the same
// answers: once a frame is enough. A table with nothing in it (+960) belongs to a view that has not been here.
BANJO_RENUT_HOOK_RAW(sub_82696C08) {
  thread_local uint32_t done_view = 0, done_state = 0;
  thread_local uint64_t done_frame = 0;
  const uint32_t view = ctx.r3.u32, state = LoadBE(base, view + 4);
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  if (Enabled() && view == done_view && state == done_state && frame == done_frame && LoadBE(base, view + 960) > 0)
    return;
  done_view = view, done_state = state, done_frame = frame;
  const uint32_t object = t_object;
  t_object = 0;
  t_flares = view;
  __imp__sub_82696C08(ctx, base);
  t_flares = 0;
  t_object = object;
}

// The scene by Umbra, for one view [sub_8274AF88(the view's number, the view, ...)]. The view: +4 its state (the same one every
// frame), +64 the view matrix (its third column is where the camera looks), +384 where it is.
BANJO_RENUT_HOOK_RAW(sub_8274AF88) {
  if (!UmbraHistoryOn()) {
    __imp__sub_8274AF88(ctx, base);
    return;
  }
  const uint32_t view = ctx.r4.u32;
  const auto at = [&](uint32_t offset) { return std::bit_cast<float>(LoadBE(base, view + offset)); };
  const float eye[3] = {at(384), at(388), at(392)}, forward[3] = {at(72), at(88), at(104)};
  if (g_umbra.Camera(LoadBE(base, view + 4), eye, forward))
    st_umbra_cuts.fetch_add(1, std::memory_order_relaxed);
  ++t_in_umbra;
  __imp__sub_8274AF88(ctx, base);
  --t_in_umbra;
}

// Umbra goes through the scene once [sub_82DE8DF8(the walk, the objects it may leave out)].
BANJO_RENUT_HOOK_RAW(sub_82DE8DF8) {
  if (!t_in_umbra) {
    __imp__sub_82DE8DF8(ctx, base);
    return;
  }
  TellUmbra(base);
  constexpr uint32_t kCounts[3] = {kUmbraCounts + 316, kUmbraCounts + 504, kUmbraCounts + 508};
  uint32_t before[3];
  for (int i = 0; i < 3; ++i)
    before[i] = LoadBE(base, kCounts[i]);
  __imp__sub_82DE8DF8(ctx, base);
  for (int i = 0; i < 3; ++i)
    st_umbra_found[i].fetch_add(LoadBE(base, kCounts[i]) - before[i], std::memory_order_relaxed);
}

// Umbra: whether the answer to the oldest of its questions is there [sub_82DE3AE0(the walk: +416 the questions, +424 the
// oldest's number, +428 the one after the newest)].
BANJO_RENUT_HOOK_RAW(sub_82DE3AE0) {
  if (!t_in_umbra || t_umbra) {
    __imp__sub_82DE3AE0(ctx, base);
    return;
  }
  const uint32_t walk = ctx.r3.u32, oldest = LoadBE(base, walk + 424);
  me2nx::UmbraHistory::Question objects;
  if (oldest != LoadBE(base, walk + 428))
    ReadUmbraItem(base, LoadBE(base, LoadBE(base, walk + 416) + oldest * 4), objects);
  t_umbra = &objects;
  __imp__sub_82DE3AE0(ctx, base);
  t_umbra = nullptr;
}

// Sleep(ms) [sub_82C39310]. The engine answers Umbra's "the processor is idle" with Sleep(0). On the console that is over at
// once; here a thread of this priority sleeps 0.1 ms, 20 to 35 times a frame (run 4: 2.3 to 3.5 ms of each), and the answer
// is not waited for anyway.
BANJO_RENUT_HOOK_RAW(sub_82C39310) {
  if (t_in_umbra && ctx.r3.u32 == 0) {
    st_umbra_naps.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  __imp__sub_82C39310(ctx, base);
}
