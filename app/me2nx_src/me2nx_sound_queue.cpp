// ME2-NX (2027-01-01): no silence while the sound engine is late.
//
// The sound goes through two of the game's libraries. Its engine (Wwise, thread 82E12D80) mixes everything into blocks of 21 ms
// and keeps two of them with its one voice in XAudio2; the films have a voice of their own. XAudio2 (thread 82FD7FD0) makes 5.3 ms
// of output from the voices each time the SDK asks for it, always: a voice that has nothing then is silence. So a block that came
// some milliseconds late was a gap, although the output had finished sound for longer than that, and there were 67 of them in run
// 22's seven minutes ("the sound can get a little bit laggy"). Why they came late: switch_guest_thread_priority, me2nx_main.cpp.
//
// With what is here the SDK (switch_audio_system.cpp, PumpTick) knows how many blocks the voices have. It asks for nothing while
// one is empty and plays what it has, and it keeps audio_switch_refill_frames ready for that.
//
// DAO-NX carries this from a port of another release of the game (me2_audio_gate.cpp), where it ended the gaps. The places here are this
// release's: XAudio2's three classes of source voices (tables at 82088890, 82088A08, 82088A98) count their blocks at + 152, one
// more in SubmitSourceBuffer (the tables' entry 19) and one less at a block's end; Wwise asks for the same number (GetState,
// entry 23, in sub_82E41B78) to know whether it has to make another.
#include <atomic>
#include <chrono>
#include <cstdint>

#include <rex/audio/audio_system.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_sound_queue.h"

REXCVAR_DEFINE_BOOL(me2nx_sound_queue, true, "ME2/CPU",
                    "The sound output waits for a sound engine that is late and plays what it has, instead of a silence; off = as the "
                    "console, which was never late")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82FC10A8);  // SubmitSourceBuffer: samples
REX_EXTERN(__imp__sub_82FC2408);  // ... XMA
REX_EXTERN(__imp__sub_82FC4580);  // ... the third kind
REX_EXTERN(__imp__sub_82FC6AE8);  // DestroyVoice

namespace {
constexpr uint32_t kBlocksLeft = 152;

me2nx::sound::Streams g_streams;
std::atomic<uint8_t*> g_base{nullptr};

int64_t Now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The output's thread, every 5.3 ms.
int BlocksLeft() {
  static const bool on = REXCVAR_GET(me2nx_sound_queue);
  const uint8_t* base = g_base.load(std::memory_order_acquire);
  if (!on || !base) return -1;
  return g_streams.Fewest(Now(), [base](uint32_t voice) {
    return __builtin_bswap32(*reinterpret_cast<const volatile uint32_t*>(base + voice + kBlocksLeft));
  });
}

const bool g_told = (rex::audio::SetGuestVoiceProbe(&BlocksLeft), true);

void Submit(PPCContext& ctx, uint8_t* base, PPCFunc* game) {
  const uint32_t voice = ctx.r3.u32;
  game(ctx, base);
  if (int32_t(ctx.r3.u32) < 0) return;
  g_streams.Given(voice, Now());
  g_base.store(base, std::memory_order_release);
}
}  // namespace

// HRESULT (voice*, const XAUDIO2_BUFFER*, const XAUDIO2_BUFFER_WMA*)
REX_HOOK_RAW(sub_82FC10A8) { Submit(ctx, base, __imp__sub_82FC10A8); }
REX_HOOK_RAW(sub_82FC2408) { Submit(ctx, base, __imp__sub_82FC2408); }
REX_HOOK_RAW(sub_82FC4580) { Submit(ctx, base, __imp__sub_82FC4580); }

// void (voice*)
REX_HOOK_RAW(sub_82FC6AE8) {
  g_streams.Gone(ctx.r3.u32);
  __imp__sub_82FC6AE8(ctx, base);
}
