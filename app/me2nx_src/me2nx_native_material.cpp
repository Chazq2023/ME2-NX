// ME2-NX (2027-01-01): the hooks of me2nx_material.h: a material's constants and textures, natively.
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_material.h"
#include "me2nx_material_memo.h"

REXCVAR_DEFINE_BOOL(me2nx_native_material, true, "ME2/CPU",
                    "A material's constants and textures are set in native code; off = the game's own")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(me2nx_material_memo, true, "ME2/CPU",
                    "A material that is set again for the next lamp is taken from the last time (me2nx_material_memo.h)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_825DD2C0);  // FMaterialPixelShaderParameters::Set(parameters, context)
REX_EXTERN(__imp__sub_822EC168);  // SetPixelShaderValue of a number(parameter, value*)
REX_EXTERN(__imp__sub_822C8CD8);  // ... of a vector(parameter, value*, which of an array)
REX_EXTERN(__imp__sub_822C8B90);  // ... of a matrix(parameter, value*)
REX_EXTERN(__imp__sub_822EA4D8);  // SetVertexShaderValue of a matrix(parameter, value*)
REX_EXTERN(__imp__sub_827CC480);  // RHISetSamplerState(sampler, filters, texture)
REX_EXTERN(__imp__sub_826A3A88);  // FSceneTextureShaderParameters::Set(parameters, view, filter)

namespace {
using namespace me2nx::material;

bool On() {
  static const bool on = REXCVAR_GET(me2nx_native_material);
  return on;
}

// The function at an address. Only some dozen are ever asked for here.
PPCFunc* At(uint32_t address) {
  struct Known {
    uint32_t address = 0;
    PPCFunc* function = nullptr;
  };
  thread_local Known known[64];
  Known& k = known[(address >> 2) * 2654435761u >> 26];
  if (k.address != address) k = {address, rex::runtime::ResolveIndirectFunction(address)};
  return k.function;
}
PPCFunc* Virtual(const uint8_t* base, uint32_t object, uint32_t offset) {
  return At(Load(base, Load(base, object) + offset));
}

void Texture(PPCContext& ctx, uint8_t* base, uint32_t sampler, uint32_t filters, uint32_t texture) {
  if (SetTexture(base, sampler, filters, texture)) return;
  ctx.r3.u64 = sampler, ctx.r4.u64 = filters, ctx.r5.u64 = texture;
  __imp__sub_827CC480(ctx, base);
}
}  // namespace

REX_HOOK_RAW(sub_822EC168) {
  if (On()) SetConstant<kPixel>(base, ctx.r3.u32, ctx.r4.u32, 4);
  else __imp__sub_822EC168(ctx, base);
}
REX_HOOK_RAW(sub_822C8CD8) {
  if (On()) SetConstant<kPixel>(base, ctx.r3.u32, ctx.r4.u32, 16, ctx.r5.u32);
  else __imp__sub_822C8CD8(ctx, base);
}
REX_HOOK_RAW(sub_822C8B90) {
  if (On()) SetConstant<kPixel>(base, ctx.r3.u32, ctx.r4.u32, 64);
  else __imp__sub_822C8B90(ctx, base);
}
REX_HOOK_RAW(sub_822EA4D8) {
  if (On()) SetConstant<kVertex>(base, ctx.r3.u32, ctx.r4.u32, 64);
  else __imp__sub_822EA4D8(ctx, base);
}
REX_HOOK_RAW(sub_827CC480) {
  if (On()) Texture(ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  else __imp__sub_827CC480(ctx, base);
}

REX_HOOK_RAW(sub_825DD2C0) {
  if (!On()) {
    __imp__sub_825DD2C0(ctx, base);
    return;
  }
  static Memo memo;  // of the thread that draws: MemoScope is only on there
  static const bool remember = REXCVAR_GET(me2nx_material_memo);
  const uint32_t parameters = ctx.r3.u32, context = ctx.r4.u32, stack = ctx.r1.u32;
  const uint32_t frame = stack - 160, scratch = frame + 96;
  Store(base, frame, stack);
  ctx.r1.u64 = frame;
  SetMaterial(
      base, parameters, context, scratch,
      [&](uint32_t object, uint32_t offset, uint32_t a, uint32_t b) {
        PPCFunc* const function = Virtual(base, object, offset);
        ctx.r3.u64 = object, ctx.r4.u64 = a, ctx.r5.u64 = b;
        function(ctx, base);
        return ctx.r3.u32;
      },
      [&](uint32_t sampler, uint32_t filters, uint32_t texture) { Texture(ctx, base, sampler, filters, texture); },
      [&](uint32_t scene_parameters, uint32_t view) {
        ctx.r3.u64 = scene_parameters, ctx.r4.u64 = view, ctx.r5.u64 = 0;
        __imp__sub_826A3A88(ctx, base);
      },
      remember && g_memo_on ? &memo : nullptr, g_scene);
  ctx.r1.u64 = stack;
}
