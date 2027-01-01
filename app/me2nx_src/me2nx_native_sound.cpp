// ME2-NX (2027-01-01): the hooks of me2nx_sound.h, the sound engine's inner loops natively.
//
// The other half of what makes its thread lighter is a setting: Wwise asks the console for its speakers and mixes every
// sound for each of them. The SDK said six (Dolby Digital), and folded them into the Switch's two at the end; it now says
// stereo (audio_speaker_config in me2nx_main.cpp), and the game mixes two.
#include <cstdint>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_sound.h"

REXCVAR_DEFINE_BOOL(me2nx_native_sound, true, "ME2/CPU",
                    "The sound engine's mixing and its change of a sound's speed natively; off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82E40AD0);  // adds one channel of a sound to a channel of the mix
REX_EXTERN(__imp__sub_82E4A188);  // another speed, one channel of 16-bit samples
REX_EXTERN(__imp__sub_82E4A510);  // the same for two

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
