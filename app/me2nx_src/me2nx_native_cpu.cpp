// ME2-NX (2026-12-31), from ME1-NX's file of this name: routines of the game that make it stutter, natively. Mass Effect 2's
// engine is a later one, and each was found again in its code:
//
// - sub_827AFE00, Unreal's garbage collection. ME1-NX has the search for what is still used on several cores (55 to 60 ms on
//   one). Mass Effect 2 does that itself: its search [sub_827C3168] shares the objects among four threads. Here they only
//   get more of the processor while it lasts.
// - sub_827AF930, the deletion of what a collection found, a slice a frame. The game gives a slice 2 ms, but looks at the
//   clock only every 100 places of the list, and not at all while it tells all objects that they will go (new in Mass
//   Effect 2): here after every object, and the slice is smaller in a frame that is full.
// - sub_822C1E88, the next object of a class among all of them, when a script asks. me2nx_object_names.h.
// - sub_8279C5E8, the number of a name. me2nx_object_names.h.
//
// - sub_82335DB0, the thread that draws: it goes before the game's other threads on its core.
//
// And what every thread does all the time: sub_82D55AA0, sub_82D51500 and sub_82D55A00 are the game's memcpy, memmove and
// memset: eight bytes at a time, and one at a time from an odd address.
//
// Not here, of ME1-NX's: Scaleform's search for a glyph's place (Mass Effect 2's Scaleform is another version, without that
// packer) and the names of a class's properties (no such function; to be looked for in the first runs' stacks).
//
// All give what the game's own code gives; tools/tests/native_cpu runs that code (the PowerPC of the user's copy, in a
// small interpreter) and this file on the same memory and compares.
#include <chrono>
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ppc.h>

#include "me2nx_collision_watch.h"
#include "me2nx_memory_guard.h"
#include "me2nx_object_names.h"
#include "me2nx_tick.h"

REXCVAR_DEFINE_BOOL(me2nx_native_purge, true, "ME2/CPU",
                    "The deletion of unused objects natively, with a look at the clock after each; off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_native_lookups, true, "ME2/CPU",
                    "The game's searches for objects of a class and for names natively; off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(me2nx_gc_all_cores, true, "ME2/CPU",
                    "The threads that search for unused objects may use the main thread's core while it waits for them")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(me2nx_physics_first, true, "ME2/CPU",
                    "The physics' threads work on the main thread's core, before it: it waits for them")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_physics_steps, true, "ME2/CPU",
                    "A slow frame does not make more steps of the physics than one at 30 fps, but longer ones; off = the game's "
                    "rule: one each 20 ms")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(me2nx_draw_core, 2, "ME2/CPU",
                     "The only core the game's drawing thread runs on; -1 = any but the main thread's, as the system likes")
    .range(-1, 3)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_draw_priority, true, "ME2/CPU",
                    "The game's drawing thread goes before its sound, physics and loading threads where they share a core; "
                    "off = they take turns of 10 ms")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if REX_PLATFORM_SWITCH
REXCVAR_DECLARE(bool, switch_main_core_spin);
extern "C" void RexSwitchSetCurrentThreadPriority(int priority);  // sdk/src/core/threading_switch.cpp
extern "C" bool RexPinCurrentGuestThread(int core);  // sdk/src/system/xthread.cpp
extern "C" unsigned long long RexSwitchProcessCoreMask(void);
extern "C" void RexSwitchPerfWatchThisThread(int which);  // sdk/src/ui/switch_perf.cpp: 0 the main thread, 1 the one that draws
extern "C" void RexThreadSetAloneOnCore(bool alone);  // sdk/src/core/threading_posix.cpp
extern "C" void RexSetGuestThreadBoost(uint32_t entry, int priority, uint32_t mask, bool on);  // sdk/src/system/xthread.cpp
#endif

REX_EXTERN(__imp__sub_827AFE00);  // UObject::CollectGarbage
REX_EXTERN(__imp__sub_827AF930);  // UObject::IncrementalPurgeGarbage
REX_EXTERN(__imp__sub_827A2680);  // UObject::ConditionalFinishDestroy
REX_EXTERN(__imp__sub_8249B988);  // TArray<INT>::AddItem(array, item*)
REX_EXTERN(__imp__sub_822B0F58);  // a TArray's memory gets its new size (array, bytes, align)
REX_EXTERN(__imp__sub_82C39310);  // Sleep(ms)
REX_EXTERN(__imp__sub_823362B8);  // after a full purge: waits for the rendering thread
REX_EXTERN(__imp__sub_822C1E88);  // the next object of a class
REX_EXTERN(__imp__sub_8279C5E8);  // FName::Init
REX_EXTERN(__imp__sub_82D55AA0);  // memcpy
REX_EXTERN(__imp__sub_82335DB0);  // FRenderingThread::Run
REX_EXTERN(__imp__sub_830463B0);  // the physics' threads
REX_EXTERN(__imp__sub_825D9FD0);  // FRBPhysScene::TickRBScene

namespace {

using Clock = std::chrono::steady_clock;
double MsSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

uint32_t Load(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}
void Store(uint8_t* base, uint32_t va, uint32_t v) {
  *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v);
}

// Calls a guest function with up to four integer arguments (r3 to r6); what it returns.
uint32_t Call(PPCFunc* function, PPCContext& ctx, uint8_t* base, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0,
              uint64_t d = 0) {
  PPCRegister* const arguments[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6};
  const uint64_t values[] = {a, b, c, d};
  for (int i = 0; i < 4; ++i) arguments[i]->u64 = values[i];
  function(ctx, base);
  return ctx.r3.u32;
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

// Guest function pointers looked up once.
class Targets {
 public:
  PPCFunc* Get(uint32_t address) {
    Entry& e = entries_[(address >> 2) & (kEntries - 1)];
    if (e.address != address) {
      e.function = rex::runtime::ResolveIndirectFunction(address);
      e.address = address;
    }
    return e.function;
  }

 private:
  static constexpr uint32_t kEntries = 256;
  struct Entry {
    uint32_t address = 0;
    PPCFunc* function = nullptr;
  };
  Entry entries_[kEntries];
};

constexpr uint32_t kObjects = 0x833F1ECCu;        // GObjObjects: the pointers, how many
constexpr uint32_t kFirstCollected = 0x833D91A4u;
constexpr uint32_t kCollecting = 0x833CE7E0u;     // a collection is running
constexpr uint32_t kPurging = 0x833D9154u;        // the deletion of the last one's objects has begun
constexpr uint32_t kToPurge = 0x833D919Cu;        // there are objects to delete
constexpr uint32_t kFinished = 0x833D9198u;       // each has let go of what it holds; now the memory
constexpr uint32_t kPurgeIndex = 0x833D91A0u;     // how far in GObjObjects
constexpr uint32_t kWaiting = 0x833F1F08u;        // TArray<INT>: the places of those not ready to let go yet
constexpr uint32_t kWaitingCount = 0x833D91B4u;   // how many of them still are not
constexpr uint32_t kObjectsSeen = 0x833D91C0u;    // how many objects the last collection looked at
constexpr uint32_t kObjectsPurged = 0x833D91C4u;  // and how many were deleted since
constexpr uint32_t kKeepSeen = 0x833D702Cu;       // set: kObjectsSeen becomes the number deleted
constexpr uint32_t kFreeing = 0x833D7050u, kFreeingFlagged = 0x833CE7F4u;  // while an object is freed; and its flag 0x200
constexpr uint32_t kAllocator = 0x833C6790u;      // GMalloc: virtual +40 gives empty pages back
constexpr uint32_t kLostByte = 11, kLost = 0x02;  // of an object's flags at +8: found unreachable

}  // namespace

// The search for what is still used, done by four threads of the game's (entry 827BCB58), while its main thread waits for
// each round of theirs. That thread has core 0 alone and the four share the other cores with everything else: in a fight the
// 20 ms became 35 to 65 (run 10). Until the collection is over they may use core 0 too and go before the other game
// threads; for that the waiting thread has to sleep between two looks, or the core would never be free.
class HelpersFirst {
 public:
  explicit HelpersFirst(bool on) : on_(on && REXCVAR_GET(me2nx_gc_all_cores)) { Set(true); }
  ~HelpersFirst() { Set(false); }

 private:
  void Set(bool begin) const {
#if REX_PLATFORM_SWITCH
    if (!on_) return;
    RexThreadSetAloneOnCore(!begin && REXCVAR_GET(switch_main_core_spin));
    RexSetGuestThreadBoost(0x827BCB58u, 0x3A, 0xF, begin);
#endif
  }
  [[maybe_unused]] const bool on_;
};

// void UObject::CollectGarbage(EObjectFlags keep, UBOOL full) [sub_827AFE00].
REX_HOOK_RAW(sub_827AFE00) {
  const me2nx::tick::Scope part(&ctx, me2nx::tick::kGc);
  const auto start = Clock::now();
  const bool full = ctx.r4.u32 != 0;
  {
    const HelpersFirst helpers(part.inside());
    __imp__sub_827AFE00(ctx, base);
  }
  REXLOG_INFO("[gc] {:.1f} ms{}, {} objects", MsSince(start), full ? " with the deletion" : "", Load(base, kObjects + 4));
}

// void UObject::IncrementalPurgeGarbage(UBOOL bUseTimeLimit) [sub_827AF930]: a slice a frame of what a collection left to
// do. Every object found unreachable is asked whether it is ready to go (IsReadyForFinishDestroy, virtual +52) and lets go
// of what it holds then [sub_827A2680]; those that are not are asked again until they are; then each is deleted (+8). The
// game goes on from kPurgeIndex in each of the steps, so a slice can end after any object.
REX_HOOK_RAW(sub_827AF930) {
  const me2nx::tick::Scope part(&ctx, me2nx::tick::kPurge);
  if (!REXCVAR_GET(me2nx_native_purge)) return __imp__sub_827AF930(ctx, base);
  if (!Load(base, kToPurge)) return;
  const auto start = Clock::now();
  const bool timed = ctx.r3.u32 != 0;
  const double limit_ms = part.inside() ? me2nx::tick::Limit(2.0, 1.0) : 2.0;
  const auto over = [&] { return timed && MsSince(start) > limit_ms; };
  const Frame frame(ctx, base, 256);
  static Targets targets;
  const auto ask = [&](uint32_t obj, uint32_t at, uint64_t argument = 0) {
    return Call(targets.Get(Load(base, Load(base, obj) + at)), ctx, base, obj, argument);
  };
  const auto lost = [&](uint32_t obj) { return obj && (base[obj + kLostByte] & kLost); };
  const auto count = [&] { return int32_t(Load(base, kObjects + 4)); };
  const auto object = [&](int32_t i) { return Load(base, Load(base, kObjects) + uint32_t(i) * 4); };
  constexpr int32_t kLook = 64;  // places without an object to delete pass quickly

  Store(base, kCollecting, 1);
  Store(base, kPurging, 1);
  bool late = false;
  if (!Load(base, kFinished)) {
    int32_t index = int32_t(Load(base, kPurgeIndex));
    while (!late && index < count()) {
      const uint32_t obj = object(index);
      const bool work = lost(obj);
      if (work) {
        if (ask(obj, 52)) {
          me2nx::memory::g_deleting.store(obj, std::memory_order_relaxed);
          Call(__imp__sub_827A2680, ctx, base, obj);
          me2nx::memory::g_deleting.store(0, std::memory_order_relaxed);
        } else {
          Call(__imp__sub_8249B988, ctx, base, kWaiting, kPurgeIndex);
          Store(base, kWaitingCount, Load(base, kWaitingCount) + 1);
        }
        index = int32_t(Load(base, kPurgeIndex));
      }
      Store(base, kPurgeIndex, uint32_t(++index));
      if (work || index % kLook == 0) late = over();
    }
    if (index == count()) {
      while (int32_t(Load(base, kWaitingCount)) > 0) {
        int32_t place = 0;
        while (!late && place < int32_t(Load(base, kWaitingCount))) {
          const uint32_t obj = object(int32_t(Load(base, Load(base, kWaiting) + uint32_t(place) * 4)));
          if (ask(obj, 52)) {
            Call(__imp__sub_827A2680, ctx, base, obj);
            const uint32_t last = Load(base, kWaitingCount) - 1, list = Load(base, kWaiting);
            Store(base, kWaitingCount, last);
            Store(base, list + uint32_t(place) * 4, Load(base, list + last * 4));
          } else {
            ++place;
          }
          late = over();
        }
        if (timed) break;
        if (int32_t(Load(base, kWaitingCount)) > 0) Call(__imp__sub_82C39310, ctx, base, 0);
      }
      if (Load(base, kWaitingCount) == 0) {
        Store(base, kWaiting + 4, 0);
        if (Load(base, kWaiting + 8) != 256) {
          Store(base, kWaiting + 8, 256);
          Call(__imp__sub_822B0F58, ctx, base, kWaiting, 4, 8);
        }
        Store(base, kFinished, 1);
        Store(base, kPurgeIndex, Load(base, kFirstCollected));
      }
    }
  }
  if (Load(base, kFinished) && !late) {
    int32_t index = int32_t(Load(base, kPurgeIndex));
    while (!late && index < count()) {
      const uint32_t obj = object(index);
      const bool work = lost(obj);
      if (work) {
        const uint32_t before = Load(base, kFreeingFlagged);
        Store(base, kFreeingFlagged, (Load(base, obj + 12) & 0x200) != 0);
        Store(base, kFreeing, 1);
        me2nx::memory::g_deleting.store(obj, std::memory_order_relaxed);
        ask(obj, 8, 1);
        me2nx::memory::g_deleting.store(0, std::memory_order_relaxed);
        Store(base, kFreeingFlagged, before);
        Store(base, kFreeing, 0);
        Store(base, kObjectsPurged, Load(base, kObjectsPurged) + 1);
        index = int32_t(Load(base, kPurgeIndex));
        if (part.inside()) ++me2nx::tick::g_state.deleted;
      }
      Store(base, kPurgeIndex, uint32_t(++index));
      if (work || index % kLook == 0) late = over();
    }
    if (index == count()) {
      Store(base, kPurging, 0);
      Store(base, kFinished, 0);
      Store(base, kToPurge, 0);
      Store(base, kPurgeIndex, Load(base, kFirstCollected));
      if (Load(base, kKeepSeen)) Store(base, kObjectsSeen, Load(base, kObjectsPurged));
    }
  }
  Store(base, kCollecting, 0);
  if (!timed) {
    Call(__imp__sub_823362B8, ctx, base);
    ask(Load(base, kAllocator), 40);
  }
}

// ---- lookups ----

// void TObjectIterator::operator++ [sub_822C1E88]: +0 the class, +4 the index in GObjObjects, +8 the flags that make it pass
// an object over (all of them: it finds none).
REX_HOOK_RAW(sub_822C1E88) {
  if (!REXCVAR_GET(me2nx_native_lookups)) {
    __imp__sub_822C1E88(ctx, base);
    return;
  }
  const uint32_t iterator = ctx.r3.u32;
  Store(base, iterator + 4,
        uint32_t(me2nx::NextObject(base, Load(base, kObjects), int32_t(Load(base, kObjects + 4)), Load(base, iterator),
                                   me2nx::GuestU64(base, iterator + 8), int32_t(Load(base, iterator + 4)))));
}

// void FName::Init(FName* out, const wchar_t* text, int number, EFindName find, UBOOL split) [sub_8279C5E8]. `find`: 0
// only look, 1 add when it is not there, 2 also take over the text's capitals.
static me2nx::NameLookup g_names;
REX_HOOK_RAW(sub_8279C5E8) {
  constexpr uint32_t kReady = 0x833F6564u;
  constexpr me2nx::NameLookup::Tables kTables{0x833A02C0u, 0x8339C2C0u};
  if (REXCVAR_GET(me2nx_native_lookups) && ctx.r6.u32 != 2 && Load(base, kReady)) {
    uint32_t number = ctx.r5.u32, entry = 0;
    const auto answer = g_names.Find(base, kTables, ctx.r4.u32, ctx.r7.u32 == 1, number, entry);
    const bool found = answer == me2nx::NameLookup::kFound;
    if (found || (answer == me2nx::NameLookup::kNotFound && ctx.r6.u32 == 0)) {
      const uint32_t out = ctx.r3.u32;
      Store(base, out, found ? uint32_t(me2nx::NameNumber(base, entry)) : 0);
      Store(base, out + 4, found ? number : 0);
      return;
    }
  }
  __imp__sub_8279C5E8(ctx, base);
}

// ---- copies ----

namespace {
// Where the generated code finds an address (its REX_RAW_ADDR). The physical pages from 0xE0000000 on are 4 KB further only
// where the host maps memory in 64 KB steps, which the Switch does not (ME1-NX, run 17: with the 4 KB there, the shaders the game
// makes at its start were copied beside their place, and it crashed).
uint8_t* At(uint8_t* base, uint32_t va) {
#if REX_PLATFORM_WIN32 || (REX_PLATFORM_MAC && REX_ARCH_ARM64)
  if (va >= 0xE0000000u) va += 0x1000u;
#endif
  return base + va;
}
}

// void* memcpy(void* to, const void* from, size_t bytes). It copies upwards: where the end of `from` is overwritten before
// it is read, the game's own code gives what the game expects.
REX_HOOK_RAW(sub_82D55AA0) {
  const uint32_t to = ctx.r3.u32, from = ctx.r4.u32, bytes = ctx.r5.u32;
  me2nx::tree::OnWrite(base, to, bytes, "memcpy");
  if (to > from && to - from < bytes) {
    __imp__sub_82D55AA0(ctx, base);
    return;
  }
  std::memmove(At(base, to), At(base, from), bytes);
}

// void* memmove(void* to, const void* from, size_t bytes)
REX_HOOK_RAW(sub_82D51500) {
  me2nx::tree::OnWrite(base, ctx.r3.u32, ctx.r5.u32, "memmove");
  std::memmove(At(base, ctx.r3.u32), At(base, ctx.r4.u32), ctx.r5.u32);
}

// void* memset(void* to, int value, size_t bytes)
REX_HOOK_RAW(sub_82D55A00) {
  me2nx::tree::OnWrite(base, ctx.r3.u32, ctx.r5.u32, "memset");
  std::memset(At(base, ctx.r3.u32), int(ctx.r4.u32 & 0xFF), ctx.r5.u32);
}

// The thread that draws, from its first command to its last [sub_82335DB0(the thread)]. All of the game's threads have the
// console's lowest priority, where the system changes between them every 10 ms; in a wide fight this one needs the whole
// frame, and waited 3 to 7 ms of it for sound, physics and loading on core 2 (run 11). One step above them it goes first
// there, and they go on on the other cores. It never keeps a core without working: its waits sleep (the SDK's MaybeYield),
// and a section it waits for gives its owner the same priority (kernel_critsec_priority_inherit).
//
// And it stays on core 2. Until run 20 it could go to cores 1 and 3 too, and the system moved it there whenever one was idle for a
// moment: then the sound's decoder on core 3, or the renderer's thread on core 1, which both go before it, stopped it each time
// they had work, 5 to 9 ms of a slow frame.
REX_HOOK_RAW(sub_82335DB0) {
#if REX_PLATFORM_SWITCH
  constexpr int kOthers = 0x3B, kDrawing = 0x3A;
  RexSwitchPerfWatchThisThread(1);
  const bool first = REXCVAR_GET(me2nx_draw_priority);
  if (first) {
    RexSwitchSetCurrentThreadPriority(kDrawing);
    REXLOG_INFO("[me2nx-cpu] the drawing thread goes before the game's others (priority {:#x}, theirs {:#x})", kDrawing, kOthers);
  }
  if (const int core = REXCVAR_GET(me2nx_draw_core); core >= 0)
    REXLOG_INFO("[me2nx-cpu] the drawing thread {} core {}", RexPinCurrentGuestThread(core) ? "stays on" : "COULD NOT be put on", core);
  __imp__sub_82335DB0(ctx, base);
  if (first) RexSwitchSetCurrentThreadPriority(kOthers);
#else
  __imp__sub_82335DB0(ctx, base);
#endif
}

// The physics' own threads [sub_830463B0(the thread)]. The main thread starts a step, does half a millisecond of other things
// and then waits for its end: what a step waits for a core, the frame waits too. On core 3 it did: before the sound there
// (run 15), but after its decoder (5 to 13 ms a frame) and beside the system, so after an explosion the main thread ran 16 to
// 20 ms of each frame and waited 25 to 30 more. Its own core had nothing to do in that time. There the physics go first, and
// it goes on when they wait. (In runs 16 to 20 they were not there yet: that core was not in their mask, and the system said no.)
REX_HOOK_RAW(sub_830463B0) {
#if REX_PLATFORM_SWITCH
  if (REXCVAR_GET(me2nx_physics_first)) {
    const bool core0 = RexPinCurrentGuestThread(0);
    RexSwitchSetCurrentThreadPriority(0x3A);
    REXLOG_INFO("[me2nx-cpu] a physics thread goes first, {}", core0 ? "on the main thread's core" : "but COULD NOT be put on the main thread's core");
  }
#endif
  __imp__sub_830463B0(ctx, base);
}

// How many steps the physics make for a frame [sub_825D9FD0(the scene, -, -, whether their number is fixed; the frame's
// seconds, a step's most)]: the frame's time by a step's, upwards, at most the world's MaxSubSteps (5); a step is 20 ms. So at
// 30 fps they are two and in a frame of 45 ms three: the physics of an explosion, which made the frame late, take half as long
// again and keep the next ones late (50 frames in a row, run 15). With this a frame up to 67 ms has two steps, none of them
// longer than a whole frame at 30 fps, and one up to 100 ms three.
REX_HOOK_RAW(sub_825D9FD0) {
  const double frame = ctx.f1.f64;
  if (REXCVAR_GET(me2nx_physics_steps) && ctx.r6.u32 == 0 && ctx.f2.f64 > 0.0 && ctx.f2.f64 < frame && frame <= 0.1) {
    const double steps = frame <= 2.0 / 30.0 + 0.001 ? 2.0 : 3.0;
    ctx.f2.f64 = std::max(ctx.f2.f64, double(float(frame / steps * 1.0001)));  // a hair more: their number is rounded up
  }
  __imp__sub_825D9FD0(ctx, base);
}
