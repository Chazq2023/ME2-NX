// ME2-NX (2027-01-01): the depth pass leaves out what is small on the screen.
//
// Before the scene in colour, the game draws the depth of everything that was visible in the last frame, so that the GPU need
// not shade what is hidden, and Umbra's questions have something to be hidden behind. Where much is in view that is 700
// draws of some 2,400, and every draw costs the thread that draws, which is the limit there (run 11). What is small on the
// screen hides next to nothing. Unreal itself left such objects out in later versions (GMinScreenRadiusForDepthPrepass).
//
// The picture is the same: the colour pass tests and writes the depth of all it draws, and nothing reads the depth buffer in
// between [sub_8274B2A8: both passes are one walk of Umbra's through the scene; the lights, decals and fog come after it].
//
// sub_82748568(the walk, the depth group) draws the lists of the pass: fixed meshes one by one, with sub_826A1750 (only
// their places) or sub_826A1838 (cut-out materials, for which the texture is needed too), and the moving objects of a list.
// The third group, what the player's view has in front of the world, stays whole.
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_passes.h"  // the next meshes' memory ahead
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_INT32(me2nx_depth_pass_min_size, 50, "ME2/CPU",
                     "Objects whose radius is less than this many thousandths of their distance are not drawn in the depth "
                     "pass, only in colour; 0 = all are, as in the game")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82748568);
REX_EXTERN(__imp__sub_826A1750);
REX_EXTERN(__imp__sub_826A1838);

namespace {

uint32_t Load(const uint8_t* base, uint32_t va) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va)); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }

// Of the thread that draws, during a pass.
struct Pass {
  uint32_t objects = 0;  // the scene's short records of its objects; 0: no pass, or one that stays whole
  float eye[3], limit;   // limit: (the smallest radius / the distance)², with the view's zoom in it
  uint32_t drawn = 0, left_out = 0;
};
thread_local Pass t_pass;

// FPrimitiveSceneInfo: +32 its number in the scene. The record of that number, 56 bytes: +0 the object, +16 its middle, +40
// its radius (sub_8269BED8 reads both for the same kind of test).
bool Small(const uint8_t* base, uint32_t object) {
  const Pass& p = t_pass;
  if (!object) return false;
  const uint32_t record = p.objects + Load(base, object + 32) * 56;
  if (Load(base, record) != object) return false;
  const float x = LoadF(base, record + 16) - p.eye[0], y = LoadF(base, record + 20) - p.eye[1],
              z = LoadF(base, record + 24) - p.eye[2], radius = LoadF(base, record + 40);
  return radius * radius < (x * x + y * y + z * z) * p.limit;
}

// A fixed mesh of the pass's lists: +4 the FStaticMesh, and its +216 the object it is a part of.
bool SmallMesh(const uint8_t* base, uint32_t element) {
  if (!t_pass.objects) return false;
  const bool small = Small(base, Load(base, Load(base, element + 4) + 216));
  ++(small ? t_pass.left_out : t_pass.drawn);
  return small;
}

// The list for the look ahead: the pass's fixed meshes, but those that will be left out. Each step of the way to an object's
// record is asked for at all the meshes before the next one is made.
void LookAt(const uint8_t* base, uint32_t scene, uint32_t group, me2nx::ahead::LookAhead& list) {
  using namespace me2nx::ahead;
  struct Found {
    uint32_t entry, link, object;
    Kind kind;
  };
  thread_local std::vector<Found> found;
  found.clear();
  const uint32_t lists = scene + 308 * group;
  const MeshList kLists[] = {{lists + 48, 28, 80, 16, {104, true}},
                             {lists + 76, 36, 88, 16, {112, false}},
                             {lists + 104, 36, 88, 16, {112, false}}};
  for (const MeshList& of : kLists)
    ForEach(base, of, [&](uint32_t entry, uint32_t link) {
      Ask(base, entry);
      found.push_back({entry, link, 0, of.kind});
    });
  if (t_pass.objects) {
    for (const Found& f : found) Ask(base, me2nx::ahead::Load(base, f.entry + 4) + 216);
    for (Found& f : found)
      if ((f.object = me2nx::ahead::Load(base, me2nx::ahead::Load(base, f.entry + 4) + 216))) Ask(base, f.object + 32);
    for (const Found& f : found)
      if (f.object) Ask(base, t_pass.objects + me2nx::ahead::Load(base, f.object + 32) * 56, 56);
  }
  for (const Found& f : found)
    if (!t_pass.objects || !Small(base, f.object)) list.Add(f.entry, f.link, f.kind);
}

// The pass itself, with the look ahead.
void Draw(PPCContext& ctx, uint8_t* base, uint32_t scene, uint32_t group) {
  me2nx::ahead::LookAhead* const list = me2nx::ahead::Begin();
  if (list) LookAt(base, scene, group, *list);
  me2nx::ahead::Draw(list, me2nx::ahead::kDepth, ctx, base, __imp__sub_82748568);
}

void Report() {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last = Clock::now();
  static uint64_t last_frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const double frames = frame > last_frame ? double(frame - last_frame) : 1.0;
  REXLOG_INFO("[me2nx-depth] a frame: {:.0f} objects drawn in the depth pass, {:.0f} left out as small", t_pass.drawn / frames,
              t_pass.left_out / frames);
  t_pass.drawn = t_pass.left_out = 0;
  last = now, last_frame = frame;
}

}  // namespace

REX_HOOK_RAW(sub_82748568) {
  static const float smallest = float(REXCVAR_GET(me2nx_depth_pass_min_size)) / 1000.0f;
  const uint32_t walk = ctx.r3.u32, group = ctx.r4.u32;
  const uint32_t scene = Load(base, walk + 44), view = Load(base, walk + 36);
  // FSceneView: +384 where it is, its fourth number above 0 for a view from a point; +496 how much nearer its zoom brings things.
  const float zoom = LoadF(base, view + 496);
  if (smallest <= 0.0f || group != 1 || !(LoadF(base, view + 396) > 0.0f) || !(zoom > 0.0f)) {
    Draw(ctx, base, scene, group);
    return;
  }
  for (int i = 0; i < 3; ++i) t_pass.eye[i] = LoadF(base, view + 384 + 4 * i);
  t_pass.limit = smallest * smallest * zoom * zoom;
  t_pass.objects = Load(base, scene + 1280);
  // The moving objects of this group: an array of them, which the game empties after the pass.
  constexpr uint32_t kMoving = 160 + 12;
  const uint32_t list = Load(base, walk + kMoving), count = Load(base, walk + kMoving + 4);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t object = Load(base, list + i * 4);
    if (Small(base, object)) continue;
    Store(base, list + 4 * kept++, object);
  }
  Store(base, walk + kMoving + 4, kept);
  t_pass.drawn += kept, t_pass.left_out += count - kept;
  Draw(ctx, base, scene, group);
  t_pass.objects = 0;
  Report();
}

REX_HOOK_RAW(sub_826A1750) {
  if (!SmallMesh(base, ctx.r4.u32)) __imp__sub_826A1750(ctx, base);
}
REX_HOOK_RAW(sub_826A1838) {
  if (!SmallMesh(base, ctx.r4.u32)) __imp__sub_826A1838(ctx, base);
}
