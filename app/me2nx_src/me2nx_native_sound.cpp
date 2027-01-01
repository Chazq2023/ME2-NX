// ME2-NX (2027-01-01): the hooks of me2nx_sound.h and me2nx_reverb.h, the sound engine's inner loops natively.
//
// The game could also mix for two speakers instead of six, if the console said that it has two (audio_speaker_config): half
// the work, and run 11 had it. But the game's echo is another one then, and speech sounded "through a tin can". So it is six
// as on a console with a receiver, folded into the Switch's two at the end, and the loops are what got faster.
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_reverb.h"
#include "me2nx_sound.h"

REXCVAR_DEFINE_BOOL(me2nx_native_sound, true, "ME2/CPU",
                    "The sound engine's mixing, its change of a sound's speed, its echo and its limiter natively; off = the "
                    "game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82E40AD0);  // adds one channel of a sound to a channel of the mix
REX_EXTERN(__imp__sub_82E4A188);  // another speed, one channel of 16-bit samples
REX_EXTERN(__imp__sub_82E4A510);  // the same for two
REX_EXTERN(__imp__sub_82E86220);  // the echo's four long lines, for six speakers
REX_EXTERN(__imp__sub_82E85600);  // its first echoes
REX_EXTERN(__imp__sub_82E86A78);  // the sound and its echo put together
REX_EXTERN(__imp__sub_82E7FF00);  // the limiter of the whole mix, for six speakers

namespace {
bool Native() {
  static const bool native = REXCVAR_GET(me2nx_native_sound);
  return native;
}

template <int kChannels>
void Speed(PPCContext& ctx, uint8_t* base, PPCFunc* game) {
  if (!Native() || !me2nx::sound::Load(base, ctx.r6.u32 + 36)) return game(ctx, base);
  ctx.r3.u64 = me2nx::sound::Resample<kChannels>(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}
}  // namespace

// void (this, float* from, float* to, float volume, float step) [sub_82E40AD0]; how many samples: this + 8. Its callers keep
// numbers in registers it does not use, so nothing of the context is changed.
REX_HOOK_RAW(sub_82E40AD0) {
  if (!Native()) return __imp__sub_82E40AD0(ctx, base);
  me2nx::sound::Mix(base, ctx.r4.u32, ctx.r5.u32, me2nx::sound::Load16(base, ctx.r3.u32 + 8), float(ctx.f1.f64),
                    float(ctx.f2.f64));
}

// AKRESULT (AkAudioBuffer* in, AkAudioBuffer* out, uint32 frames, state*)
REX_HOOK_RAW(sub_82E4A188) { Speed<1>(ctx, base, __imp__sub_82E4A188); }
REX_HOOK_RAW(sub_82E4A510) { Speed<2>(ctx, base, __imp__sub_82E4A510); }

// void (unit*, const float* in, float* out1, float* out2, float* out3, uint32 frames)
REX_HOOK_RAW(sub_82E86220) {
  if (!Native()) return __imp__sub_82E86220(ctx, base);
  me2nx::sound::EchoLines(base, ctx.r3.u32, ctx.r4.u32, {ctx.r5.u32, ctx.r6.u32, ctx.r7.u32}, ctx.r8.u32);
}

// void (state*, const float* in, float* left, float* right, uint32 frames)
REX_HOOK_RAW(sub_82E85600) {
  if (!Native() || !me2nx::sound::FirstEchoes(base, ctx.r3.u32, ctx.r4.u32, {ctx.r5.u32, ctx.r6.u32}, ctx.r7.u32))
    __imp__sub_82E85600(ctx, base);
}

// void (float* sound, const float* echo, const float* first, float dry, float dry_end, float echo, float echo_end, float
// first, float first_end, uint32 frames): the last one on the stack
REX_HOOK_RAW(sub_82E86A78) {
  if (!Native()) return __imp__sub_82E86A78(ctx, base);
  me2nx::sound::MixEcho(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, me2nx::sound::Load(base, ctx.r1.u32 + 92),
                        {float(ctx.f1.f64), float(ctx.f3.f64), float(ctx.f5.f64)},
                        {float(ctx.f2.f64), float(ctx.f4.f64), float(ctx.f6.f64)});
}

// void (limiter*, AkAudioBuffer* mix, const float* settings): the first piece after a start is the game's
REX_HOOK_RAW(sub_82E7FF00) {
  if (!Native() || base[ctx.r3.u32 + 64]) return __imp__sub_82E7FF00(ctx, base);
  me2nx::sound::Limit(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
