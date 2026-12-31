// ME1-NX (2026-12-31): areas that come and go.
//
// UWorld::UpdateLevelStreaming (sub_823A0268) looks every frame at the areas ("levels") a map is made of: which the
// player's place and the scripts want, which not any more. One that is not wanted is put on a list, and a garbage
// collection takes it out of memory: 15 to 25 ms, in a frame that has 33. While any is on the list, no other is loaded
// ahead (only one that has to be seen at once), so the collection is run in the same frame (sub_823A18C8). The Xbox 360
// had the memory for one of them or the other.
//
// On the Presidium that was every two seconds of a fight (run 26): two areas of ~2,250 and ~3,150 objects took turns, each
// loaded again from the SD card (3 ms of every frame), made part of the world (7 ms) and collected.
//
// With kRoom of the console's memory free, the collection waits for the next one there is anyway (every 30 s at the
// latest, TimeBetweenPurgingPendingKillObjects), and the others are loaded meanwhile. The engine has both already: areas
// stay on the list while others are being loaded, and one that is wanted again is taken off it, still loaded.
//
// What was changed in an area (a crate opened, someone dead) is written down when it is collected (sub_8239F8D0) and when
// the game is saved (sub_82970510), which looks at all areas still loaded, those on the list too.
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_logging.h"
#include "me2nx_tick.h"

REXCVAR_DEFINE_BOOL(me2nx_keep_levels, true, "ME2/CPU",
                    "Areas that are not needed any more stay loaded until the next garbage collection, when there is memory "
                    "for it; off = a collection for each, as the game does")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_823A18C8);  // collects when areas are to go
REX_EXTERN(__imp__sub_82811340);  // GlobalMemoryStatus(MEMORYSTATUS*)

namespace {

constexpr uint32_t kRoom = 64u << 20;  // bytes; the game itself collects before it loads with less than 40 MB free

// AWorldInfo, ULevelStreaming (sub_823A1550 has all of them)
constexpr uint32_t kStreamingLevels = 668, kTimeSeconds = 740;
constexpr uint32_t kPackageName = 60, kLoadedLevel = 68, kFlags = 96;
constexpr uint32_t kAskedFor = 0x40000000u, kToGo = 0x20000000u;
constexpr uint32_t kNames = 0x82EC2608u;  // FName::Names: pointers to entries, the text at + 16

uint32_t Load(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }

std::string Name(const uint8_t* base, uint32_t name) {
  const uint32_t names = Load(base, kNames), entry = names ? Load(base, names + 4 * Load(base, name)) : 0;
  std::string text;
  for (uint32_t at = entry + 16; entry && text.size() < 64; at += 2) {
    const uint16_t c = __builtin_bswap16(*reinterpret_cast<const uint16_t*>(base + at));
    if (!c) break;
    text += c < 128 ? char(c) : '?';
  }
  return text;
}

// What the console has free, as the game asks for it. Leaves r3 to r12 changed.
uint32_t FreeMemory(PPCContext& ctx, uint8_t* base) {
  const uint32_t stack = ctx.r1.u32, frame = stack - 160, status = frame + 96;
  Store(base, frame, stack);
  ctx.r1.u64 = frame;
  ctx.r3.u64 = status;
  __imp__sub_82811340(ctx, base);
  ctx.r1.u64 = stack;
  return Load(base, status + 12);  // dwAvailPhys
}

struct Kept {
  bool now = false;        // a collection is put off since the frame before
  uint32_t times = 0;
  std::vector<uint32_t> state;  // of each area, for the log
};
Kept g_kept;  // the game's thread's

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

// void (UWorld*, UBOOL* to_go, UBOOL* being_loaded, UBOOL* wanted_at_once, UBOOL* forced) [sub_823A18C8]: collects, and
// takes `to_go` and `forced` back, when there are areas to go and none is being loaded.
REX_HOOK_RAW(sub_823A18C8) {
  const uint32_t world = ctx.r3.u32, to_go = ctx.r4.u32, loading = ctx.r5.u32, wanted = ctx.r6.u32, forced = ctx.r7.u32;
  static const bool keep = REXCVAR_GET(me2nx_keep_levels);
  const bool tell = me2nx::logging::On();
  const uint32_t level = Load(base, world + 84);
  const uint32_t info = level && Load(base, level + 64) ? Load(base, Load(base, level + 60)) : 0;
  const bool going = Load(base, to_go) != 0;
  if (!info || !me2nx::tick::Inside(&ctx) || !(tell || (keep && going))) {
    __imp__sub_823A18C8(ctx, base);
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
  __imp__sub_823A18C8(ctx, base);
}
