// ME1-NX (2026-12-30): routines of the game that made it stutter, natively.
//
// The call stacks of every frame over 45 ms (runs 11 and 12, handheld, CPU 1326 MHz; tools/hitch_report.py) put the
// stutters of play in the game's own thread, in a few loops. It has ~18 ms of work in a frame of 33, so ~12 ms more fit.
//
// - sub_82302CF0, Unreal's garbage collection, every 30 s (TimeBetweenPurgingPendingKillObjects) and whenever the game
//   asks for one, which it does in a fight: 55 to 60 ms. me2nx_gc_mark.h: on several cores. (Run 12 had only prefetches
//   and still one core: a quarter faster, not enough.)
// - sub_82B5FE38, ~80 ms for each HUD or menu movie opened for the first time: Scaleform's search for a glyph's place in
//   a font texture. me2nx_rect_packer.h. (Run 12: 13 to 17 ms.)
// - sub_82210970, 30 ms: the next object of a class among all 64,000, when a script asks. me2nx_object_names.h.
// - sub_82389648, 27 ms in one frame of a dialogue: the number of a name. me2nx_object_names.h.
// - sub_8244BD40, 2 ms of every frame while a weapon fires: the names of a class's properties. me2nx_property_names.h.
//
// And what every thread does all the time: sub_82AC4AF0, sub_82AC5400 and sub_82AC4A50 are the game's memcpy, memmove and
// memset. The profile of run 16 has the first as the most executed function of the game (8.5 % of all that was counted),
// the samples of run 11 as the largest of the game's thread (4 % of its work): eight bytes at a time, and one at a time
// from an odd address.
//
// All give what the game's own code gives; tools/tests/native_cpu runs that code (the PowerPC of the user's copy, in a
// small interpreter) and this file on the same memory and compares.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ppc.h>

#include "me2nx_gc_mark.h"
#include "me2nx_object_names.h"
#include "me2nx_property_names.h"
#include "me2nx_rect_packer.h"
#include "me2nx_tick.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"  // StartLongLivedThread

#if REX_PLATFORM_SWITCH
#include "me/me_platform_compat.h"  // the priority and core helpers
extern "C" void RexSwitchPerfNameThisThread(const char* name);
#endif

REXCVAR_DEFINE_BOOL(me2nx_native_gc, true, "ME2/CPU",
                    "The game's garbage collection natively and on several cores; off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(me2nx_native_gc_helpers, 3, "ME2/CPU",
                     "Threads that help the game's own with a garbage collection, one a core from core 1 on (0 to 3)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_native_glyph_packer, true, "ME2/CPU",
                    "The search for a glyph's place in a font texture natively; off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_native_lookups, true, "ME2/CPU",
                    "The game's searches for objects of a class, for names and for a class's properties natively; off = the "
                    "game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82B5FE38);  // the packer's search
REX_EXTERN(__imp__sub_82B5F1C0);  // its list of rectangles gets another size
REX_EXTERN(__imp__sub_82B5F288);  // its list of anchors gets another size
REX_EXTERN(__imp__sub_82B5F8D8);  // one anchor less
REX_EXTERN(__imp__sub_82B60B18);  // the glyphs of one font texture
REX_EXTERN(__imp__sub_82302CF0);  // UObject::CollectGarbage
REX_EXTERN(__imp__sub_82AC4AF0);  // memcpy
REX_EXTERN(__imp__sub_823029B8);  // UObject::IncrementalPurgeGarbage
REX_EXTERN(__imp__sub_82210A50);  // UClass::StaticClass
REX_EXTERN(__imp__sub_82303830);  // UClass::AssembleReferenceTokenStream
REX_EXTERN(__imp__sub_82248CC0);  // a TArray is emptied and its memory given back
REX_EXTERN(__imp__sub_8230B728);  // UObject::ConditionalBeginDestroy
REX_EXTERN(__imp__sub_822FE7B0);  // after a full purge
REX_EXTERN(__imp__sub_82210970);  // the next object of a class
REX_EXTERN(__imp__sub_82389648);  // FName::Init
REX_EXTERN(__imp__sub_8244BD40);  // the names of an object's properties that can be animated
REX_EXTERN(__imp__sub_82210298);  // FArray::Add(count, bytes, align): the first new element's index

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

// ---- the glyph packer ----

// The game opens movies on its game thread; should another thread ever do it at the same time, it gets the game's code.
std::atomic_flag g_packing = ATOMIC_FLAG_INIT;
me2nx::Packer g_packer;
std::atomic<uint32_t> g_pack_searches{0}, g_pack_placed{0};

struct PackHost {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t packer;
  void GrowRects(uint32_t count) { Call(__imp__sub_82B5F1C0, ctx, base, packer + 16, count); }
  void GrowAnchors(uint32_t count) { Call(__imp__sub_82B5F288, ctx, base, packer + 32, count); }
  void DropLastAnchor() { Call(__imp__sub_82B5F8D8, ctx, base, packer + 32, 0); }
};

}  // namespace

// bool PlaceRect(packer, int* x, int* y, int width, int height) [sub_82B5FE38]. +0 of the packer: the texture's
// description (virtuals +20 width, +28 height).
REX_HOOK_RAW(sub_82B5FE38) {
  if (!REXCVAR_GET(me2nx_native_glyph_packer) || g_packing.test_and_set(std::memory_order_acquire)) {
    __imp__sub_82B5FE38(ctx, base);
    return;
  }
  const uint32_t packer = ctx.r3.u32, out_x = ctx.r4.u32, out_y = ctx.r5.u32;
  const int32_t width = ctx.r6.s32, height = ctx.r7.s32;
  bool placed;
  {
    const Frame frame(ctx, base, 208);
    static Targets targets;
    const auto size = [&](uint32_t offset) {
      const uint32_t texture = Load(base, packer);
      return int32_t(Call(targets.Get(Load(base, Load(base, texture) + offset)), ctx, base, texture));
    };
    const int32_t texture_width = size(20), texture_height = size(28);
    int32_t x = 0, y = 0;
    placed = g_packer.Place(base, packer, texture_width, texture_height, width, height, PackHost{ctx, base, packer}, x, y);
    if (placed) {
      Store(base, out_x, uint32_t(x));
      Store(base, out_y, uint32_t(y));
      g_pack_placed.fetch_add(1, std::memory_order_relaxed);
    }
    g_pack_searches.fetch_add(1, std::memory_order_relaxed);
  }
  g_packing.clear(std::memory_order_release);
  ctx.r3.u64 = placed ? 1 : 0;
}

// One font texture's glyphs: only timed.
REX_HOOK_RAW(sub_82B60B18) {
  const uint32_t searches = g_pack_searches.load(std::memory_order_relaxed);
  const uint32_t placed = g_pack_placed.load(std::memory_order_relaxed);
  const auto start = Clock::now();
  __imp__sub_82B60B18(ctx, base);
  const uint32_t n = g_pack_searches.load(std::memory_order_relaxed) - searches;
  if (n)
    REXLOG_INFO("[glyphs] a font's {} glyphs drawn into textures in {:.1f} ms ({} searches for a place)",
                g_pack_placed.load(std::memory_order_relaxed) - placed, MsSince(start), n);
}

// ---- the garbage collection ----

namespace {

constexpr uint32_t kObjects = 0x82EC12E0u;         // GObjObjects: the pointers, how many
constexpr uint32_t kFirstCollected = 0x82EAE9E8u;
constexpr uint32_t kPermanentPool = 0x82EAE9F0u;   // its two ends
constexpr uint32_t kObjectsSeen = 0x82EAE950u;     // how many objects the last collection looked at
constexpr uint32_t kObjectsPurged = 0x82EAE954u;   // and how many were deleted since
constexpr uint32_t kCollecting = 0x82EAA088u;      // a collection is running
constexpr uint32_t kPurging = 0x82EAE9D8u;         // the deletion of the last one's objects has begun
constexpr uint32_t kToPurge = 0x82EAE9E0u;         // there are objects to delete
constexpr uint32_t kFinished = 0x82EAE9DCu;        // each has let go of what it holds; now the memory
constexpr uint32_t kPurgeIndex = 0x82EAE9E4u;      // how far in GObjObjects
constexpr uint32_t kPurgeLooks = 0x82EC52B4u;      // counted for the game's own look at the clock
constexpr uint32_t kKeepSeen = 0x82EAC8C8u;        // set: kObjectsSeen becomes the number deleted
constexpr uint32_t kFreeing = 0x82EAC8E4u, kFreeingFlagged = 0x82EAA09Cu;  // while an object is freed; and its flag 0x200
constexpr uint32_t kBefore = 0x82E87454u, kAfter = 0x82E8742Cu;  // ten functions each, called around a collection
constexpr uint32_t kListener = 0x82EAA0ACu;        // an object told (virtual +12) once the destruction has begun
constexpr uint32_t kPurgeTime = 0x821BEA10u;       // the time argument of a purge without a limit

struct GcHost {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t array;  // the guest's array the game's AddReferencedObjects add to; + 12 the object being followed

  static Targets& Functions() {
    static Targets t;
    return t;
  }

  uint32_t ObjectList() const { return Load(base, kObjects); }
  uint32_t ObjectCount() const { return Load(base, kObjects + 4); }
  uint32_t PendingKill(uint32_t obj) {
    return Call(Functions().Get(Load(base, Load(base, obj) + 56)), ctx, base, obj);
  }
  void BuildTokens(uint32_t cls) { Call(__imp__sub_82303830, ctx, base, cls); }
  void AddReferences(uint32_t obj, std::vector<uint32_t>& added) {
    Store(base, array + 12, obj);
    Call(Functions().Get(Load(base, Load(base, obj) + 216)), ctx, base, obj, array);
    const uint32_t count = Load(base, array + 4), list = Load(base, array);
    for (uint32_t i = 0; i < count; ++i) added.push_back(Load(base, list + i * 4));
    Store(base, array + 4, 0);
  }
};

me2nx::GcPass<GcHost> g_gc;

// The helper threads: asleep but for the ~10 ms of a collection. Above the threads they share their cores with, because
// the game's thread waits for them.
class GcHelpers {
 public:
  void Wake() {
    if (!started_) {
      started_ = true;
      // Not std::thread::detach: the console's C library has none, it throws (run 13 ended there).
      for (int i = 1; i <= REXCVAR_GET(me2nx_native_gc_helpers); ++i)
        banjo::renut_gpu::StartLongLivedThread(&Thread, 256u << 10);
    }
    {
      std::lock_guard lock(mutex_);
      ++pass_;
    }
    wake_.notify_all();
  }

 private:
  static void Thread();
  void Loop(int index) {
#if REX_PLATFORM_SWITCH
    RexSwitchPerfNameThisThread("gc helper");
    (void)RexSwitchSetCurrentThreadPriorityOk(0x2B);
    if (!RexSwitchPinCurrentThreadToCore(index)) return;  // not this process's core
#endif
    uint64_t seen = 0;
    for (;;) {
      {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [&] { return pass_ != seen; });
        seen = pass_;
      }
      g_gc.Help(index);
    }
  }
  std::mutex mutex_;
  std::condition_variable wake_;
  uint64_t pass_ = 0;
  std::atomic<int> threads_{0};
  bool started_ = false;  // the game's thread's
};
GcHelpers& Helpers() {
  static GcHelpers* const helpers = new GcHelpers;  // never destroyed: the threads wait on it until the process ends
  return *helpers;
}
void GcHelpers::Thread() {
  GcHelpers& all = Helpers();
  all.Loop(all.threads_.fetch_add(1, std::memory_order_relaxed) + 1);
}

}  // namespace

// void UObject::CollectGarbage(EObjectFlags keep, UBOOL full) [sub_82302CF0]
REX_HOOK_RAW(sub_82302CF0) {
  const me2nx::tick::Scope part(&ctx, me2nx::tick::kGc);
  const auto start = Clock::now();
  if (!REXCVAR_GET(me2nx_native_gc)) {
    __imp__sub_82302CF0(ctx, base);
    REXLOG_INFO("[gc] the game's own code: {:.1f} ms", MsSince(start));
    return;
  }
  const uint64_t keep = ctx.r3.u64;
  const bool full = ctx.r4.u32 != 0;
  const Frame frame(ctx, base, 192);
  const auto tell = [&](uint32_t list) {
    for (uint32_t i = 0; i < 10; ++i)
      if (const uint32_t function = Load(base, list + i * 4)) Call(GcHost::Functions().Get(function), ctx, base);
  };
  const auto purge = [&] {
    const uint32_t bits = Load(base, kPurgeTime);
    float seconds;
    std::memcpy(&seconds, &bits, 4);
    ctx.f1.f64 = double(seconds);
    const me2nx::tick::Scope part(&ctx, me2nx::tick::kPurge);
    Call(__imp__sub_823029B8, ctx, base, 0);
  };

  tell(kBefore);
  Store(base, kCollecting, 1);
  if (Load(base, kPurging) || Load(base, kToPurge)) purge();  // what the collection before left

  const uint32_t array = frame.At(96);
  for (uint32_t i = 0; i < 16; i += 4) Store(base, array + i, 0);
  me2nx::GcGlobals globals;
  globals.class_class = Call(__imp__sub_82210A50, ctx, base);
  globals.first = Load(base, kFirstCollected);
  globals.permanent_low = Load(base, kPermanentPool);
  globals.permanent_high = Load(base, kPermanentPool + 4);
  globals.keep = keep;
  globals.plain_kill = 0x822419B8u;
  globals.actor_kill = 0x8225C188u;
  globals.component_kill = 0x8244C768u;
  globals.no_references = 0x823621D0u;
  GcHost host{ctx, base, array};
  static std::vector<uint32_t> unreachable;
  const auto pass_start = Clock::now();
  const me2nx::GcCounts counts = g_gc.Run(base, globals, host, unreachable, [] { Helpers().Wake(); });
  const double pass_ms = MsSince(pass_start);
  Store(base, kObjectsSeen, counts.seen);
  Call(__imp__sub_82248CC0, ctx, base, array);

  for (const uint32_t obj : unreachable)
    if (base[obj + me2nx::kGcFlagLostByte] & me2nx::kGcFlagLost) Call(__imp__sub_8230B728, ctx, base, obj);
  if (const uint32_t listener = Load(base, kListener))
    Call(GcHost::Functions().Get(Load(base, Load(base, listener) + 12)), ctx, base, listener);
  Store(base, kToPurge, 1);
  Store(base, kObjectsPurged, 0);
  if (full) {
    purge();
    Call(__imp__sub_822FE7B0, ctx, base);
  }
  Store(base, kCollecting, 0);
  tell(kAfter);
  REXLOG_INFO("[gc] {:.1f} ms{}, {:.1f} of it finding {} unreachable of {} objects ({} threads; {} followed, {} by the "
              "game's own code too; {} references, {} cleared)",
              MsSince(start), full ? " with the deletion" : "", pass_ms, unreachable.size(), counts.seen, g_gc.Threads(),
              counts.followed, counts.own_code, counts.references, counts.cleared);
}

// void UObject::IncrementalPurgeGarbage(UBOOL bUseTimeLimit, FLOAT) [sub_823029B8]: a slice a frame of what a collection
// left to do. First every object found unreachable is told (IsReadyForFinishDestroy, virtual +44, until it is; then
// FinishDestroy, +48), then each is deleted (+8). The game stops after 2 ms (it does not read the second argument), but
// while deleting it looks at the clock only every 100 places of the list: here after every object, and the slice is
// smaller in a frame that is full.
REX_HOOK_RAW(sub_823029B8) {
  const me2nx::tick::Scope part(&ctx, me2nx::tick::kPurge);
  if (!REXCVAR_GET(me2nx_native_gc)) return __imp__sub_823029B8(ctx, base);
  if (!Load(base, kToPurge)) return;
  const auto start = Clock::now();
  const bool timed = ctx.r3.u32 != 0;
  const double limit_ms = part.inside() ? me2nx::tick::Limit(2.0, 1.0) : 2.0;
  const auto over = [&] { return timed && MsSince(start) > limit_ms; };
  const Frame frame(ctx, base, 224);
  const auto virtual_function = [&](uint32_t obj, uint32_t at) {
    return GcHost::Functions().Get(Load(base, Load(base, obj) + at));
  };
  const auto lost = [&](uint32_t obj) { return obj && (base[obj + me2nx::kGcFlagLostByte] & me2nx::kGcFlagLost); };
  const auto count = [&] { return int32_t(Load(base, kObjects + 4)); };
  const auto object = [&](int32_t i) { return Load(base, Load(base, kObjects) + uint32_t(i) * 4); };
  constexpr int32_t kLook = 64;  // places without an object to delete pass quickly

  Store(base, kCollecting, 1);
  Store(base, kPurging, 1);
  int32_t index = int32_t(Load(base, kPurgeIndex));
  bool late = false;
  if (!Load(base, kFinished)) {
    while (!late && index < count()) {
      const uint32_t obj = object(index);
      bool work = false, next = true;
      if (lost(obj)) {
        work = true;
        next = Call(virtual_function(obj, 44), ctx, base, obj) != 0;
        if (next) {
          Store(base, kObjectsPurged, Load(base, kObjectsPurged) + 1);
          const uint32_t flags = Load(base, obj + 12);
          if (Load(base, obj + 4) != 0xFFFFFFFFu && !(flags & 0x10000)) {
            Store(base, obj + 12, (flags & ~0x20u) | 0x10000);
            Call(virtual_function(obj, 48), ctx, base, obj);
          }
        }
        index = int32_t(Load(base, kPurgeIndex));
      }
      if (next) Store(base, kPurgeIndex, uint32_t(++index));
      Store(base, kPurgeLooks, Load(base, kPurgeLooks) + 1);
      if (work || index % kLook == 0) late = over();
    }
    if (index == count()) {
      Store(base, kFinished, 1);
      Store(base, kPurgeIndex, 0);
      index = 0;
    }
  }
  if (Load(base, kFinished) && !late) {
    while (!late && index < count()) {
      const uint32_t obj = object(index);
      const bool work = lost(obj);
      if (work) {
        const uint32_t before = Load(base, kFreeingFlagged);
        Store(base, kFreeingFlagged, (Load(base, obj + 12) & 0x200) != 0);
        Store(base, kFreeing, 1);
        Call(virtual_function(obj, 8), ctx, base, obj, 1);
        Store(base, kFreeingFlagged, before);
        Store(base, kFreeing, 0);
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
}

// ---- lookups ----

// void TObjectIterator::operator++ [sub_82210970]: +0 the class, +4 the index in GObjObjects. An object that a
// collection found unreachable is passed over, and while 0x82EAC8CC is 0 one that is still being loaded.
REX_HOOK_RAW(sub_82210970) {
  if (!REXCVAR_GET(me2nx_native_lookups)) {
    __imp__sub_82210970(ctx, base);
    return;
  }
  const uint32_t iterator = ctx.r3.u32;
  const uint64_t skip = (1ull << 33) | (Load(base, 0x82EAC8CCu) == 0 ? 1ull << 42 : 0);
  Store(base, iterator + 4,
        uint32_t(me2nx::NextObject(base, Load(base, kObjects), int32_t(Load(base, kObjects + 4)), Load(base, iterator), skip,
                                 int32_t(Load(base, iterator + 4)))));
}

// void FName::Init(FName* out, const wchar_t* text, int number, EFindName find, UBOOL split) [sub_82389648]. `find`: 0
// only look, 1 add when it is not there, 2 also take over the text's capitals.
static me2nx::NameLookup g_names;
REX_HOOK_RAW(sub_82389648) {
  constexpr uint32_t kReady = 0x82EC52B0u;
  constexpr me2nx::NameLookup::Tables kTables{0x82E97C98u, 0x82E98098u};
  if (REXCVAR_GET(me2nx_native_lookups) && ctx.r6.u32 != 2 && Load(base, kReady)) {
    uint32_t number = ctx.r5.u32, entry = 0;
    const auto answer = g_names.Find(base, kTables, ctx.r4.u32, ctx.r7.u32 == 1, number, entry);
    const bool found = answer == me2nx::NameLookup::kFound;
    if (found || (answer == me2nx::NameLookup::kNotFound && ctx.r6.u32 == 0)) {
      const uint32_t out = ctx.r3.u32;
      Store(base, out, found ? Load(base, entry) : 0);
      Store(base, out + 4, found ? number : 0);
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82389648(ctx, base);
}

// void (UObject* object, TArray<FName>* out) [sub_8244BD40]: the names are added to `out`. The game's thread's.
static me2nx::PropertyNames g_properties;
REX_HOOK_RAW(sub_8244BD40) {
  static bool g_wrong = false;
  const uint32_t object = ctx.r3.u32, out = ctx.r4.u32, type = Load(base, object + 52);
  if (!REXCVAR_GET(me2nx_native_lookups) || g_wrong || !type || !me2nx::tick::Inside(&ctx)) {
    __imp__sub_8244BD40(ctx, base);
    return;
  }
  me2nx::PropertyNames::Class& c = g_properties.Of(base, type);
  if (!c.known || ++c.uses % me2nx::PropertyNames::kCheck == 0) {
    const uint32_t before = Load(base, out + 4);
    __imp__sub_8244BD40(ctx, base);
    const uint32_t after = Load(base, out + 4);
    me2nx::PropertyNames::Names names(after - before);
    if (!names.empty()) std::memcpy(names.data(), base + Load(base, out) + 8 * before, 8 * names.size());
    if (c.known && names != c.names) {
      g_wrong = true;
      REXLOG_WARN("[native-cpu] the properties of class {:08X} are {} names, not the {} kept: the game's own code from here on",
                  type, names.size(), c.names.size());
    }
    c.names = std::move(names), c.known = true;
    return;
  }
  if (c.names.empty()) return;
  const uint32_t first = Call(__imp__sub_82210298, ctx, base, out, c.names.size(), 8, 8);
  std::memcpy(base + Load(base, out) + 8 * first, c.names.data(), 8 * c.names.size());
}

// ---- copies ----

namespace {
// Where the generated code finds an address (its REX_RAW_ADDR). The physical pages from 0xE0000000 on are 4 KB further only
// where the host maps memory in 64 KB steps, which the Switch does not (run 17: with the 4 KB there, the shaders the game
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
REX_HOOK_RAW(sub_82AC4AF0) {
  const uint32_t to = ctx.r3.u32, from = ctx.r4.u32, bytes = ctx.r5.u32;
  if (to > from && to - from < bytes) {
    __imp__sub_82AC4AF0(ctx, base);
    return;
  }
  std::memmove(At(base, to), At(base, from), bytes);
}

// void* memmove(void* to, const void* from, size_t bytes)
REX_HOOK_RAW(sub_82AC5400) { std::memmove(At(base, ctx.r3.u32), At(base, ctx.r4.u32), ctx.r5.u32); }

// void* memset(void* to, int value, size_t bytes)
REX_HOOK_RAW(sub_82AC4A50) { std::memset(At(base, ctx.r3.u32), int(ctx.r4.u32 & 0xFF), ctx.r5.u32); }
