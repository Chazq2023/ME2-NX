// ME1-NX (2026-12-31): the bones of the characters, natively (me2nx_bones.h). On the Citadel ~120 skeletons a frame took 8 of
// the game thread's 33 ms (run 24); these loops and their waits for the memory were a quarter of that (run 19's stacks).
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_bones.h"

REXCVAR_DEFINE_BOOL(me2nx_native_bones, true, "ME2/CPU",
                    "The loops over a skeleton's bones in native code, with the same result");

REX_EXTERN(__imp__sub_824C2318);  // USkeletalMeshComponent::ComposeSkeleton
REX_EXTERN(__imp__sub_826545D0);  // the matrices for the GPU
REX_EXTERN(__imp__sub_824E5AB8);  // UPhysicsAsset's box around a skeleton
REX_EXTERN(__imp__sub_82262ED8);  // Cast<UAnimTree>
REX_EXTERN(__imp__sub_82210368);  // FArray::Empty(size, alignment, room)
REX_EXTERN(__imp__sub_82210298);  // FArray::Add(count, size, alignment)

// void USkeletalMeshComponent::ComposeSkeleton(TArray<FBoneAtom>& atoms, TArray<BYTE>& required) [sub_824C2318]
REX_HOOK_RAW(sub_824C2318) {
  using namespace me2nx::bones;
  const uint32_t component = ctx.r3.u32, atoms = ctx.r4.u32, required = ctx.r5.u32;
  if (REXCVAR_GET(me2nx_native_bones)) {
    ctx.r3.u64 = Load(base, component + kAnimations);
    __imp__sub_82262ED8(ctx, base);
    const uint32_t tree = ctx.r3.u32;
    if (CanCompose(base, component, tree)) {
      Compose(base, component, atoms, required, tree, [&](uint32_t bone) {
        // An array of that one bone, on the guest's stack.
        const uint32_t stack = ctx.r1.u32, frame = stack - 128;
        const auto store = [&](uint32_t va, uint32_t v) {
          v = __builtin_bswap32(v);
          std::memcpy(base + va, &v, 4);
        };
        store(frame, stack), store(frame + 96, bone), store(frame + 100, 1), store(frame + 104, 1);
        ctx.r1.u64 = frame;
        ctx.r3.u64 = component, ctx.r4.u64 = atoms, ctx.r5.u64 = frame + 96;
        __imp__sub_824C2318(ctx, base);
        ctx.r1.u64 = stack;
      });
      return;
    }
    ctx.r3.u64 = component, ctx.r4.u64 = atoms, ctx.r5.u64 = required;
  }
  __imp__sub_824C2318(ctx, base);
}

// void UpdateRefToLocalMatrices(TArray<FMatrix>& out, USkeletalMeshComponent*, INT lod) [sub_826545D0]
REX_HOOK_RAW(sub_826545D0) {
  using namespace me2nx::bones;
  if (!REXCVAR_GET(me2nx_native_bones)) {
    __imp__sub_826545D0(ctx, base);
    return;
  }
  const uint32_t out = ctx.r3.u32, component = ctx.r4.u32, lod = ctx.r5.u32;
  const uint32_t count = RefCount(base, component);
  ctx.r4.u64 = 64, ctx.r5.u64 = 8, ctx.r6.u64 = count;
  __imp__sub_82210368(ctx, base);
  ctx.r3.u64 = out, ctx.r4.u64 = count, ctx.r5.u64 = 64, ctx.r6.u64 = 8;
  __imp__sub_82210298(ctx, base);
  RefToLocal(base, Load(base, out), component, lod);
}

// FBox UPhysicsAsset::CalcAABB(USkeletalMeshComponent*) [sub_824E5AB8]: the result's address, the asset, the component. A
// third of it was the first look at each body (+64: a list) and at its shapes (three lists from +72): they are asked for
// before.
REX_HOOK_RAW(sub_824E5AB8) {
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
  __imp__sub_824E5AB8(ctx, base);
}
