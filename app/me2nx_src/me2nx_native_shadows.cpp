// ME2-NX (2026-12-31): the shadow volumes of characters, natively (me2nx_shadow_volumes.h), and a character's mesh bent once a
// frame for all lights: the game bends it again for each, with the same bones.
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_shadow_volumes.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_native_shadows, true, "ME2/CPU",
                    "The shadow volumes of characters in native code, each mesh bent once a frame for all lights");

REX_EXTERN(__imp__sub_8254C078);  // FSkeletalMeshSceneProxy::DrawShadowVolumes(drawer, view, light, depth group)
REX_EXTERN(__imp__sub_8255BDE8);  // FSkeletalMeshObjectGPUSkin::CacheVertices(lod, again, for shadows, for hits)
REX_EXTERN(__imp__sub_8249B9D8);  // a volume's vertices for the GPU (buffer, places, count, bytes of one)
REX_EXTERN(__imp__sub_822B0F58);  // a TArray's memory gets its new size (array, bytes, align)
REX_EXTERN(__imp__sub_82615420);  // TArray<FVector>::Add(array, count)
REX_EXTERN(__imp__sub_82348BB0);  // whether a view relevance has a depth group (relevance*, group)
REX_EXTERN(sub_827CF6F0);         // RHICreateIndexBuffer(result*, bytes of one, bytes, resource array)
REX_EXTERN(sub_827CF898);         // RHILockIndexBuffer(buffer, offset)
REX_EXTERN(sub_822C9338);         // FRefCountedObject::Release
REX_EXTERN(sub_82A7E880);         // D3D: the lock of a buffer
REX_EXTERN(sub_82A7EB80);         // D3D: and its end

namespace {
using me2nx::shadows::Load;

void Store(uint8_t* base, uint32_t va, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}

// Room on the guest's stack for the calls and what is passed to them by address, given back at the end.
class Frame {
 public:
  Frame(PPCContext& ctx, uint8_t* base, uint32_t size) : ctx_(ctx), stack_(ctx.r1.u32) {
    Store(base, stack_ - size, stack_);
    ctx.r1.u64 = stack_ - size;
  }
  ~Frame() { ctx_.r1.u64 = stack_; }
  uint32_t At(uint32_t offset) const { return ctx_.r1.u32 + offset; }

 private:
  PPCContext& ctx_;
  const uint32_t stack_;
};

uint32_t Call(PPCFunc* function, PPCContext& ctx, uint8_t* base, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0,
              uint32_t d = 0, uint32_t e = 0, uint32_t f = 0, uint32_t g = 0, uint32_t h = 0) {
  ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.r5.u64 = c, ctx.r6.u64 = d;
  ctx.r7.u64 = e, ctx.r8.u64 = f, ctx.r9.u64 = g, ctx.r10.u64 = h;
  function(ctx, base);
  return ctx.r3.u32;
}
PPCFunc* Virtual(const uint8_t* base, uint32_t object, uint32_t offset) {
  return rex::runtime::ResolveIndirectFunction(Load(base, Load(base, object) + offset));
}

// The meshes bent in this frame. What was bent stays in the object's own list and in the GPU's buffer; here is only what it
// was made from. A buffer someone else fills makes all of it void (g_filled).
struct Bent {
  uint32_t object, lod, model, vertices, list, count, buffer, filled;
  uint64_t frame, bones;
  bool operator==(const Bent&) const = default;
};
constexpr uint32_t kBentKept = 64;
thread_local Bent t_bent[kBentKept];
std::atomic<uint32_t> g_filled{0};

uint64_t Hash(const uint8_t* p, uint32_t bytes) {
  uint64_t h = bytes;
  for (uint32_t i = 0; i + 8 <= bytes; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    h = (h ^ w) * 0x9E3779B97F4A7C15u;
    h ^= h >> 29;
  }
  return h;
}

// sub_8249B9D8: each place twice, one after the other, with 0 behind the first and 1 behind the second (that one is moved
// away from the light by the vertex shader).
void Fill(PPCContext& ctx, uint8_t* base, uint32_t shadow, uint32_t places, uint32_t count, uint32_t size) {
  const uint32_t buffer = Load(base, Load(base, shadow + 20) + 8);
  const Frame frame(ctx, base, 128);
  Store(base, frame.At(84), 0x03000000);
  const uint32_t bytes = Load(base, buffer + 24) & ~3u;
  const uint32_t to = Call(sub_82A7E880, ctx, base, buffer, 10, 0, bytes, 0, bytes, Load(base, buffer + 28) & 0x03FFFFFCu, 0);
  const uint8_t* from = base + places;
  uint8_t* near = base + to;
  uint8_t* far = near + 16 * uint64_t(count);
  const uint32_t one = __builtin_bswap32(0x3F800000u);
  for (uint32_t i = 0; i < count; ++i, from += size, near += 16, far += 16) {
    uint32_t v[4];
    std::memcpy(v, from, 12);
    v[3] = 0;
    std::memcpy(near, v, 16);
    v[3] = one;
    std::memcpy(far, v, 16);
  }
  const uint32_t locked = Load(base, Load(base, shadow + 20) + 8);
  Call(sub_82A7EB80, ctx, base, locked, Load(base, locked + 24) & ~3u, 0);
}
}  // namespace

REX_HOOK_RAW(sub_8249B9D8) {
  g_filled.fetch_add(1, std::memory_order_relaxed);
  if (!REXCVAR_GET(me2nx_native_shadows)) {
    __imp__sub_8249B9D8(ctx, base);
    return;
  }
  Fill(ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// void FSkeletalMeshObjectGPUSkin::CacheVertices(INT lod, UBOOL again, UBOOL shadow, UBOOL) [sub_8255BDE8]
// The object: +24 the mesh, +40 its levels of detail (+16 the volume's buffer, +36 how large), +52 the level bent last, +56 the
// list of places, +68 what the game's thread left for this frame (+4 the bones' matrices).
REX_HOOK_RAW(sub_8255BDE8) {
  using namespace me2nx::shadows;
  constexpr uint32_t kMostBones = 256;
  const uint32_t object = ctx.r3.u32, lod = ctx.r4.u32;
  const uint32_t made = Load(base, object + 68), bones = made ? Load(base, made + 4) : 0, bone_count = made ? Load(base, made + 8) : 0;
  if (!REXCVAR_GET(me2nx_native_shadows) || (made && (!bone_count || bone_count > kMostBones))) {
    __imp__sub_8255BDE8(ctx, base);
    return;
  }
  const uint32_t level = Load(base, Load(base, object + 40) + 4 * lod);
  const uint32_t model = Load(base, Load(base, Load(base, object + 24) + 160) + 4 * lod);
  if ((Load(base, object + 52) == lod && !ctx.r5.u32) || !ctx.r6.u32 || !made || !Load(base, level + 36)) return;
  const uint32_t count = Load(base, model + kVertexCount), shadow = level + 16;
  Bent now{object, lod, model, Load(base, model + kVertices), Load(base, object + 56), count, Load(base, Load(base, shadow + 20) + 8),
           g_filled.load(std::memory_order_relaxed), g_sa2_game_frames.load(std::memory_order_relaxed),
           Hash(base + bones, bone_count * 64)};
  Bent& kept = t_bent[(object >> 4) % kBentKept];
  if (kept == now && Load(base, object + 60) == count && Load(base, object + 52) == lod) return;

  Store(base, object + 60, 0);
  if (Load(base, object + 64) != count) {
    Store(base, object + 64, count);
    Call(__imp__sub_822B0F58, ctx, base, object + 56, 12, 8);
  }
  Call(__imp__sub_82615420, ctx, base, object + 56, count);
  thread_local Matrix matrices[kMostBones];
  for (uint32_t i = 0; i < bone_count; ++i) matrices[i] = me2nx::bones::LoadMatrix(base + bones + 64 * i);
  now.list = Load(base, object + 56);
  Bend(base, model, matrices, bone_count, base + now.list);
  Fill(ctx, base, shadow, now.list, count, 12);
  Store(base, object + 52, lod);
  kept = now;
}

// void FSkeletalMeshSceneProxy::DrawShadowVolumes(FShadowVolumeDrawInterface*, const FSceneView*, const FLightSceneInfo*, UINT)
// [sub_8254C078]
REX_HOOK_RAW(sub_8254C078) {
  using namespace me2nx::shadows;
  const uint32_t proxy = ctx.r3.u32, drawer = ctx.r4.u32, view = ctx.r5.u32, light = ctx.r6.u32, group = ctx.r7.u32;
  const uint32_t object = Load(base, proxy + 152);
  // Where the object keeps its bent places, by the function that would look which triangles face the light.
  const uint32_t facing = object ? Load(base, Load(base, object) + 40) : 0;
  const uint32_t places_at = facing == 0x8255BC98u ? 56 : facing == 0x825589A0u ? 64 : 0, size = places_at == 56 ? 12 : 28;
  if (!REXCVAR_GET(me2nx_native_shadows) || !places_at) {
    __imp__sub_8254C078(ctx, base);
    return;
  }
  const Frame frame(ctx, base, 432);
  const uint32_t result = frame.At(96), to_local = frame.At(128), to_world = frame.At(192);
  const uint32_t relevance = Call(Virtual(base, proxy, 44), ctx, base, result, proxy, view);
  if (!Call(__imp__sub_82348BB0, ctx, base, relevance, group)) return;
  const uint32_t lod = Call(Virtual(base, object, 52), ctx, base, object);
  const uint32_t model = Load(base, Load(base, Load(base, proxy + 148) + 160) + 4 * lod);
  if (!Load(base, model + kIndices + 4) || !Load(base, model + kEdges + 4)) return;
  Call(Virtual(base, object, 44), ctx, base, object, lod, 1, 1, 0);
  Call(Virtual(base, proxy, 80), ctx, base, proxy, view, to_world, to_local);

  float at[4];  // the light in the mesh's own space
  {
    const auto number = [&](uint32_t va) { return double(me2nx::bones::LoadF(base, va)); };
    const double x = number(light + 192), y = number(light + 196), z = number(light + 200), w = number(light + 204);
    for (uint32_t i = 0; i < 4; ++i) {
      const auto row = [&](uint32_t r) { return number(to_local + 16 * r + 4 * i); };
      at[i] = float(row(0) * x + double(float(row(1) * y + double(float(row(3) * w + double(float(row(2) * z)))))));
    }
  }
  const uint32_t triangles = uint32_t(int32_t(Load(base, model + kIndices + 4)) / 3);
  thread_local std::vector<uint8_t> away;
  thread_local std::vector<uint16_t> volume;
  if (away.size() < triangles) away.resize(triangles);
  const uint32_t room = VolumeRoom(base, model);
  if (volume.size() < room) volume.resize(room);
  Facing(base, model, base + Load(base, object + places_at), size, at, away.data());
  const uint32_t count = Volume(base, model, away.data(), volume.data());
  if (!count) return;

  Call(sub_827CF6F0, ctx, base, result, 2, 2 * count, 0);
  const uint32_t buffer = Load(base, result);
  std::memcpy(base + Call(sub_827CF898, ctx, base, buffer, 0), volume.data(), 2 * count);
  const uint32_t resource = Load(base, buffer + 8);
  Call(sub_82A7EB80, ctx, base, resource, Load(base, resource + 24), 0);
  const uint32_t factory = Call(Virtual(base, object, 32), ctx, base, object, lod);
  Call(Virtual(base, drawer, 0), ctx, base, drawer, buffer, factory, to_world, 0, count / 3, 0,
       2 * Load(base, model + kVertexCount) - 1);
  Call(sub_822C9338, ctx, base, buffer + 4 + Load(base, Load(base, buffer + 4) + 4));
}
