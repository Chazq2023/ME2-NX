// ME1-NX (2026-12-31), for Mass Effect 2 since the same day: the bones of the characters, natively (me2nx_bones.h). On ME1's
// Citadel ~120 skeletons a frame took 8 of the game thread's 33 ms; these loops and their waits for the memory were a quarter
// of that.
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_bones.h"

REXCVAR_DEFINE_BOOL(me2nx_native_bones, true, "ME2/CPU",
                    "The loops over a skeleton's bones in native code, with the same result");

REX_EXTERN(__imp__sub_8253A830);  // USkeletalMeshComponent::ComposeSkeleton, its fast form
REX_EXTERN(__imp__sub_825399E0);  // the controllers of one bone
REX_EXTERN(__imp__sub_82555668);  // the matrices for the GPU
REX_EXTERN(__imp__sub_825B2100);  // UPhysicsAsset's box around a skeleton
REX_EXTERN(__imp__sub_822B0F58);  // FArray: its memory gets its new size (array, bytes, align)
REX_EXTERN(__imp__sub_822C1CC0);  // TArray<FMatrix>::Add(array, count)

namespace {
void Store(uint8_t* base, uint32_t va, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}
}  // namespace

// UBOOL (USkeletalMeshComponent*, TArray<FBoneAtom>& atoms, TArray<BYTE>& required, for the controllers, UBOOL, UAnimTree*)
// [sub_8253A830]: 0 when it does not do it (the caller does it the slow way then).
REX_HOOK_RAW(sub_8253A830) {
  using namespace me2nx::bones;
  const uint32_t component = ctx.r3.u32, atoms = ctx.r4.u32, required = ctx.r5.u32, tree = ctx.r8.u32;
  if (!REXCVAR_GET(me2nx_native_bones) || !tree || ctx.r7.u32 || Load(base, component + kNoControllers) ||
      (Load(base, component + kLocalAtoms) & 15) || (Load(base, component + kSpaceBases) & 15)) {
    __imp__sub_8253A830(ctx, base);
    return;
  }
  const uint64_t for_controllers = ctx.r6.u64;
  const uint32_t stack = ctx.r1.u32;
  Store(base, stack - 256, stack);
  ctx.r1.u64 = stack - 256;
  Compose(base, component, atoms, required, tree, [&](uint32_t bone, uint32_t controller) {
    ctx.r3.u64 = component, ctx.r4.u64 = atoms, ctx.r5.u64 = bone, ctx.r6.u64 = controller, ctx.r7.u64 = for_controllers,
    ctx.r8.u64 = tree;
    __imp__sub_825399E0(ctx, base);
  });
  ctx.r1.u64 = stack;
  ctx.r3.u64 = 1;
}

// void UpdateRefToLocalMatrices(TArray<FMatrix>& out, USkeletalMeshComponent*, INT lod) [sub_82555668]
REX_HOOK_RAW(sub_82555668) {
  using namespace me2nx::bones;
  if (!REXCVAR_GET(me2nx_native_bones)) {
    __imp__sub_82555668(ctx, base);
    return;
  }
  const uint32_t out = ctx.r3.u32, component = ctx.r4.u32, lod = ctx.r5.u32;
  const uint32_t count = RefCount(base, component);
  Store(base, out + 4, 0);
  if (Load(base, out + 8) != count) {
    Store(base, out + 8, count);
    ctx.r3.u64 = out, ctx.r4.u64 = 64, ctx.r5.u64 = 8;
    __imp__sub_822B0F58(ctx, base);
  }
  ctx.r3.u64 = out, ctx.r4.u64 = count;
  __imp__sub_822C1CC0(ctx, base);
  RefToLocal(base, Load(base, out), component, lod);
}

// FBox UPhysicsAsset::CalcAABB(USkeletalMeshComponent*) [sub_825B2100]: the result's address, the asset, the component. A
// third of it was the first look at each body (+64: a list) and at its shapes (three lists from +72): they are asked for
// before.
REX_HOOK_RAW(sub_825B2100) {
  using namespace me2nx::bones;
  const uint32_t asset = ctx.r4.u32, list = Load(base, asset + 64);
  const int32_t count = int32_t(Load(base, asset + 68));
  for (int32_t i = 0; i < count; ++i) {
    const uint8_t* const body = base + Load(base, list + i * 4);
    Fetch(body + 64), Fetch(body + 128);
  }
  for (int32_t i = 0; i < count; ++i) {
    const uint32_t body = Load(base, list + i * 4);
    for (uint32_t shapes = body + 72; shapes < body + 108; shapes += 12) {
      if (!Load(base, shapes + 4)) continue;
      const uint8_t* const shape = base + Load(base, shapes);
      Fetch(shape), Fetch(shape + 64);
    }
  }
  __imp__sub_825B2100(ctx, base);
}
