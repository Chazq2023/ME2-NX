// ME2-NX (2027-01-01): the hooks of me2nx_look_ahead.h: the colour pass's lists, and the one function with which every fixed
// mesh is drawn.
#include <atomic>
#include <chrono>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_passes.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_look_ahead, true, "ME2/CPU",
                    "While an object is drawn, the memory for the next ones is fetched; off = each waits for its own");
REXCVAR_DECLARE(bool, me2nx_logging);  // me2nx_logging.cpp

REX_EXTERN(__imp__sub_82748750);
REX_EXTERN(__imp__sub_82691BF8);

namespace me2nx::ahead {
namespace {

thread_local LookAhead* t_list = nullptr;  // of the thread that draws

// With the log on, one frame in 32 goes without, to see what it is worth: microseconds a mesh, with and without.
struct Sum {
  double us = 0;
  uint64_t meshes = 0;
};
Sum g_sums[kPasses][2];

bool Without() {
  return REXCVAR_GET(me2nx_logging) && g_sa2_game_frames.load(std::memory_order_relaxed) % 32 == 0;
}

void Report(LookAhead& list) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last = Clock::now();
  static uint64_t last_frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const double frames = frame > last_frame ? double(frame - last_frame) : 1.0;
  const auto each = [](const Sum& s) { return s.meshes ? s.us / double(s.meshes) : 0.0; };
  REXLOG_INFO("[me2nx-ahead] a frame: {:.0f} meshes looked up ahead, {:.0f} not in the list, {:.0f} lines asked for, {:.1f} materials "
              "noted; us a mesh with and without: depth {:.1f} {:.1f}, colour {:.1f} {:.1f}, lamps {:.1f} {:.1f}",
              list.found / frames, list.lost / frames, list.asked / frames, list.written / frames, each(g_sums[kDepth][0]),
              each(g_sums[kDepth][1]), each(g_sums[kColour][0]), each(g_sums[kColour][1]), each(g_sums[kLamps][0]),
              each(g_sums[kLamps][1]));
  list.found = list.lost = list.asked = list.written = 0;
  for (auto& pass : g_sums) pass[0] = pass[1] = {};
  last = now, last_frame = frame;
}

}  // namespace

LookAhead* Begin() {
  if (!REXCVAR_GET(me2nx_look_ahead)) return nullptr;
  if (!t_list) t_list = new LookAhead;  // for as long as the program runs
  t_list->Clear();
  return t_list;
}

Notes* Writing() { return t_list ? t_list->writing() : nullptr; }

void Draw(LookAhead* list, Which which, PPCContext& ctx, uint8_t* base, void (*pass)(PPCContext&, uint8_t*)) {
  if (!list || !list->size()) {
    pass(ctx, base);
    return;
  }
  const size_t meshes = list->size();
  const bool without = Without();
  const auto begin = std::chrono::steady_clock::now();
  if (without) list->Clear();
  else list->Start(base);
  pass(ctx, base);
  list->Clear();
  Sum& sum = g_sums[which][without];
  sum.us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count();
  sum.meshes += meshes;
  Report(*list);
}

}  // namespace me2nx::ahead

// The colour pass of a group: sub_82748750(the walk, the group). Its five kinds of fixed meshes differ in how they are lit.
REX_HOOK_RAW(sub_82748750) {
  using namespace me2nx::ahead;
  LookAhead* const list = Begin();
  if (list) {
    const uint32_t scene = Load(base, ctx.r3.u32 + 44), group = 12 * ctx.r4.u32;
    const MeshList kLists[] = {{440, 44, 96, 16, {120, false}},
                               {468, 44, 96, 160, {120, false}},
                               {496, 44, 96, 160, {120, false}},
                               {524, 52, 104, 160, {128, false}},
                               {552, 44, 96, 160, {120, false}}};
    for (MeshList of : kLists) {
      of.links += scene, of.numbers += group;
      ForEach(base, of, [&](uint32_t entry, uint32_t link) { list->Add(entry, link, of.kind); });
    }
  }
  Draw(list, kColour, ctx, base, __imp__sub_82748750);
}

// FMeshDrawingPolicy::DrawMesh(the policy, the FStaticMesh): the last step of each fixed mesh in every pass.
REX_HOOK_RAW(sub_82691BF8) {
  if (me2nx::ahead::LookAhead* const list = me2nx::ahead::t_list) list->Step(base, ctx.r4.u32);
  __imp__sub_82691BF8(ctx, base);
}
