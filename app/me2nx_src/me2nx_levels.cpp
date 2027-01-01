// ME1-NX (2026-12-31): areas that come and go.
//
// UWorld::UpdateLevelStreaming (sub_8259A000) looks every frame at the areas ("levels") a map is made of: which the
// player's place and the scripts want, which not any more. One that is not wanted is put on a list, and a garbage
// collection takes it out of memory: 15 to 25 ms, in a frame that has 33. While any is on the list, no other is loaded
// ahead (only one that has to be seen at once), so the collection is run in the same frame (sub_8259B188). The Xbox 360
// had the memory for one of them or the other.
//
// On the Presidium that was every two seconds of a fight (run 26): two areas of ~2,250 and ~3,150 objects took turns, each
// loaded again from the SD card (3 ms of every frame), made part of the world (7 ms) and collected.
//
// With kRoom of the console's memory free, the collection waits for the next one there is anyway (every 30 s at the
// latest, TimeBetweenPurgingPendingKillObjects), and the others are loaded meanwhile. The engine has both already: areas
// stay on the list while others are being loaded, and one that is wanted again is taken off it, still loaded.
//
// ME2-NX (2026-12-31): Mass Effect 2's functions are the same but for the fields' places. (On the Presidium, below, is ME1.)
//
// ME2-NX (2027-01-01): and it has one more that asks for a collection each time: UMassEffectGuiManager, when it takes away
// the screens that were closed (sub_8273A090). It sets the clock of the regular one to its end, so that a collection comes
// with the same frame. Small things on the screen come and go in a fight: in run 10 there was a collection every 2 to 5 s,
// of 33 to 68 ms each, that deleted nothing. With room, the clock stays as it was, and the closed screen goes with the
// regular one, as an area does.
//
// And the regular one itself: every 30 s, 34 to 64 ms in one frame (run 11), with as many objects afterwards as before.
// With kRoomToWait free it comes every me2nx_collect_seconds.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_logging.h"
#include "me2nx_object_names.h"
#include "me2nx_tick.h"

REXCVAR_DEFINE_BOOL(me2nx_keep_levels, true, "ME2/CPU",
                    "Areas that are not needed any more stay loaded until the next garbage collection, when there is memory "
                    "for it; off = a collection for each, as the game does")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_INT32(me2nx_collect_seconds, 120, "ME2/CPU",
                     "The time between two garbage collections when there is plenty of memory; 30 = as the game does")
    .range(30, 600)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_8259B188);  // collects when areas are to go
REX_EXTERN(__imp__sub_8273A090);  // UMassEffectGuiManager: the closed screens go
REX_EXTERN(__imp__sub_82C37060);  // GlobalMemoryStatus(MEMORYSTATUS*)

namespace {

constexpr uint32_t kRoom = 64u << 20;  // bytes; the game itself collects before it loads with less than 40 MB free
constexpr uint32_t kRoomToWait = 128u << 20;
constexpr float kRegular = 30.0f;  // the game's time between two (TimeBetweenPurgingPendingKillObjects)

// AWorldInfo, ULevelStreaming (sub_8259ADF8 has all of them)
constexpr uint32_t kStreamingLevels = 704, kTimeSeconds = 776;
constexpr uint32_t kPackageName = 60, kLoadedLevel = 68, kFlags = 96;
constexpr uint32_t kAskedFor = 0x04000000u, kToGo = 0x02000000u;
// UWorld: the time since the last collection and whether the next one deletes at once; the manager's list of screens
constexpr uint32_t kWorld = 0x833C6090u, kSinceCollection = 388, kDeleteAtOnce = 392;
constexpr uint32_t kScreens = 60, kScreenFlags = 60, kScreenGoes = 0x10000000u;
constexpr uint32_t kObjectName = 44, kObjectClass = 52;

uint32_t Load(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }

std::string Name(const uint8_t* base, uint32_t at) { return me2nx::NameText(base, Load(base, at)); }

// What the console has free, as the game asks for it. Leaves r3 to r12 changed.
uint32_t FreeMemory(PPCContext& ctx, uint8_t* base) {
  const uint32_t stack = ctx.r1.u32, frame = stack - 160, status = frame + 96;
  Store(base, frame, stack);
  ctx.r1.u64 = frame;
  ctx.r3.u64 = status;
  __imp__sub_82C37060(ctx, base);
  ctx.r1.u64 = stack;
  return Load(base, status + 12);  // dwAvailPhys
}

struct Kept {
  bool now = false;        // a collection is put off since the frame before
  uint32_t times = 0;
  uint32_t screens = 0;  // the same for the screens that were closed
  std::vector<uint32_t> state;  // of each area, for the log
  float waited = 0;             // seconds the regular collection was put back since the last one
};
Kept g_kept;  // the game's thread's

// The clock of the regular collection, once a frame: two seconds before its end it is put back by one, as often as
// me2nx_collect_seconds allows. Whoever wants a collection at once sets the clock past the end, or runs one (the clock is at
// the beginning then): neither is touched.
void PutBackRegular(PPCContext& ctx, uint8_t* base, uint32_t world) {
  static const float longer = float(std::max(REXCVAR_GET(me2nx_collect_seconds), 30)) - kRegular;
  const float since = std::bit_cast<float>(Load(base, world + kSinceCollection));
  if (since < 1.0f) g_kept.waited = 0;
  if (!(since >= kRegular - 2.0f && since < kRegular) || g_kept.waited >= longer || Load(base, world + kDeleteAtOnce)) return;
  if (FreeMemory(ctx, base) < kRoomToWait) return;
  Store(base, world + kSinceCollection, std::bit_cast<uint32_t>(since - 1.0f));
  g_kept.waited += 1.0f;
}

// For the log: which area is asked for, loaded, not needed, gone.
void Tell(const uint8_t* base, uint32_t info, uint32_t free) {
  const uint32_t list = Load(base, info + kStreamingLevels), count = Load(base, info + kStreamingLevels + 4);
  if (!list || count > 1024) return;
  std::vector<uint32_t>& state = g_kept.state;
  const bool first = state.size() != count;
  state.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t level = Load(base, list + 4 * i);
    if (!level) continue;
    const uint32_t now = (Load(base, level + kFlags) & (kAskedFor | kToGo)) | uint32_t(Load(base, level + kLoadedLevel) != 0);
    const uint32_t was = state[i], changed = first ? 0 : now ^ was;
    state[i] = now;
    if (!changed) continue;
    const char* const what = changed & 1u          ? (now & 1u ? "is there" : "is gone")
                             : changed & kToGo     ? (now & kToGo ? "is not needed any more" : "is needed again, and still there")
                             : now & kAskedFor     ? "is asked for"
                                                   : "is not asked for any more";
    REXLOG_INFO("[levels] {} {}; {} MB free, {} collections put off so far", Name(base, level + kPackageName), what, free >> 20,
                g_kept.times);
  }
}

}  // namespace

// void (UWorld*, UBOOL* to_go, UBOOL* being_loaded, UBOOL* wanted_at_once, UBOOL* forced) [sub_8259B188]: collects, and
// takes `to_go` and `forced` back, when there are areas to go and none is being loaded.
REX_HOOK_RAW(sub_8259B188) {
  const uint32_t world = ctx.r3.u32, to_go = ctx.r4.u32, loading = ctx.r5.u32, wanted = ctx.r6.u32, forced = ctx.r7.u32;
  static const bool keep = REXCVAR_GET(me2nx_keep_levels);
  const bool tell = me2nx::logging::On();
  const uint32_t level = Load(base, world + 84);
  const uint32_t info = level && Load(base, level + 64) ? Load(base, Load(base, level + 60)) : 0;
  const bool going = Load(base, to_go) != 0;
  if (keep && info && me2nx::tick::Inside(&ctx)) {
    PutBackRegular(ctx, base, world);
    ctx.r3.u64 = world, ctx.r4.u64 = to_go, ctx.r5.u64 = loading, ctx.r6.u64 = wanted, ctx.r7.u64 = forced;
  }
  if (!info || !me2nx::tick::Inside(&ctx) || !(tell || (keep && going))) {
    __imp__sub_8259B188(ctx, base);
    return;
  }
  const uint32_t free = FreeMemory(ctx, base);
  if (tell) Tell(base, info, free);
  const float seconds = std::bit_cast<float>(Load(base, info + kTimeSeconds));
  if (keep && going && !Load(base, forced) && free >= kRoom && seconds > 10.0f) {  // not while a map begins
    Store(base, to_go, 0);  // as after a collection: others may be loaded
    g_kept.times += !g_kept.now;
    g_kept.now = true;
    return;
  }
  g_kept.now = false;
  ctx.r3.u64 = world, ctx.r4.u64 = to_go, ctx.r5.u64 = loading, ctx.r6.u64 = wanted, ctx.r7.u64 = forced;
  __imp__sub_8259B188(ctx, base);
}

// void UMassEffectGuiManager::(): takes the closed screens off its list, and asks for a collection for those that want one.
REX_HOOK_RAW(sub_8273A090) {
  static const bool keep = REXCVAR_GET(me2nx_keep_levels);
  const uint32_t world = Load(base, kWorld), list = ctx.r3.u32 + kScreens;
  if (!keep || !world) return __imp__sub_8273A090(ctx, base);
  const uint32_t since = Load(base, world + kSinceCollection), at_once = Load(base, world + kDeleteAtOnce);
  std::string names;
  if (me2nx::logging::On()) {
    const uint32_t screens = Load(base, list), count = Load(base, list + 4);
    for (uint32_t i = 0; i < count && count < 256; ++i) {
      const uint32_t screen = Load(base, screens + 4 * i);
      if (!screen || !(Load(base, screen + kScreenFlags) & kScreenGoes)) continue;
      names += ' ' + Name(base, screen + kObjectName) + " (" + Name(base, Load(base, screen + kObjectClass) + kObjectName) + ')';
    }
  }
  __imp__sub_8273A090(ctx, base);
  const bool asked = Load(base, world + kSinceCollection) != since;
  const uint32_t free = asked ? FreeMemory(ctx, base) : 0;
  const bool wait = asked && free >= kRoom;
  if (wait) {
    Store(base, world + kSinceCollection, since);
    Store(base, world + kDeleteAtOnce, at_once);
    ++g_kept.screens;
  }
  if (!names.empty()) {
    REXLOG_INFO("[screens] closed:{}; {}", names,
                wait    ? fmt::format("a collection waits for the regular one, {} MB free, {} times so far", free >> 20, g_kept.screens)
                : asked ? "a collection follows"
                        : "no collection asked for");
  }
}
