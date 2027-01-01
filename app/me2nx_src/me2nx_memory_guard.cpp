// ME2-NX (2027-01-01): the guard of the game's memory (me2nx_memory_guard.h says why): around the game's allocator, and the
// reports of what it found: <NRO folder>/logs/rex/rex_memory.log, whether a log is written or not. It costs a few loads a
// call; the game makes some thousand a frame.
#include "me2nx_memory_guard.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ppc.h>

#include "me2nx_collision_tree.h"
#include "me2nx_object_names.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_memory_guard, true, "ME2/CPU",
                    "Memory the game frees although it is not in use stays as it is, and a block in use is not given out again; "
                    "reports in rex_memory.log. Off = the game's own code")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_82856BB8);  // FMallocThreadSafeProxy::Malloc(bytes, align)
REX_EXTERN(__imp__sub_82856C28);  // Realloc(address, bytes, align)
REX_EXTERN(__imp__sub_82856CA0);  // Free(address)
REX_EXTERN(__imp__sub_82856D10);  // PhysicalAlloc(bytes, cache)
REX_EXTERN(__imp__sub_82856D80);  // PhysicalFree(address)

extern "C" char _start;  // the program's first byte; the same words as in me2nx_collision_tree.cpp, or the LTO link fails
#if REX_PLATFORM_SWITCH
extern "C" const char* RexSwitchLogDir(void);      // sdk/src/ui/switch_crash_hooks.c
extern "C" void RexSwitchEnsureLogDir(void);
// sdk/src/core/exception_handler_switch.cpp: what the program adds to a crash report.
extern "C" void (*g_rex_crash_more)(uint32_t address, void (*say)(const char*));
extern "C" uint8_t* RexGmBase(void);
#endif

namespace me2nx::memory {
std::atomic<uint32_t> g_deleting{0};

namespace {
using tree::BlockOf;
using tree::Load;
using tree::Plausible;

InUse g_in_use;
Events<17> g_given, g_freed;
std::atomic<uint32_t> g_reports{0}, g_refused{0};
constexpr uint32_t kMostReports = 12;
constexpr uint32_t kMostRefused = 4096;  // then the guard itself must be wrong, and it stops refusing

// The game's functions that led here, as the crash report has them: offsets in the program.
[[gnu::always_inline]] inline void Note(Event& e, uint32_t address, uint32_t bytes) {
  e.address = address, e.bytes = bytes, e.frame = uint32_t(g_sa2_game_frames.load(std::memory_order_relaxed));
#if defined(__aarch64__)
  const uint64_t image = reinterpret_cast<uint64_t>(&_start);
  const uint64_t* frame = static_cast<const uint64_t*>(__builtin_frame_address(0));
  for (uint32_t& call : e.calls) {
    call = frame ? uint32_t(frame[1] - image) : 0;
    if (!frame) continue;
    const uint64_t next = frame[0], here = reinterpret_cast<uint64_t>(frame);
    frame = next > here && next - here < (1u << 20) && !(next & 7) ? reinterpret_cast<const uint64_t*>(next) : nullptr;
  }
#endif
}

std::string NameOf(const uint8_t* base, uint32_t object) {
  std::string text;
  for (int i = 0; i < 6 && Plausible(object) && BlockOf(base, object).known; ++i, object = Load(base, object + 40)) {
    const std::string name = NameText(base, Load(base, object + 44));
    text = text.empty() ? name : name + "." + text;
  }
  return text;
}
std::string KindOf(const uint8_t* base, uint32_t object) {
  const uint32_t cls = Load(base, object + 52);
  return Plausible(cls) && BlockOf(base, cls).known ? NameText(base, Load(base, cls + 44)) : "?";
}

std::string Told(const char* what, const Event& e, uint32_t address) {
  if (e.address != address) return fmt::format("  {}: not known\n", what);
  std::string line = fmt::format("  {}: frame {}, {} bytes, by", what, e.frame, e.bytes);
  for (const uint32_t c : e.calls) line += fmt::format(" {:x}", c);
  return line + '\n';
}
std::string AboutBlock(const uint8_t* base, const char* what, uint32_t address) {
  const tree::Block b = BlockOf(base, address, true);
  if (!b.known) return fmt::format("  {} {:08X}: not the allocator's\n", what, address);
  return fmt::format("  {} {:08X}: block {:08X} of {} bytes{}{}\n", what, address, b.start, b.size,
                     b.free ? ", free in the allocator's list" : "", g_in_use.Has(b.start) ? ", in use" : "") +
         Told("  given out", g_given.Of(b.start), b.start) + Told("  freed", g_freed.Of(b.start), b.start);
}
std::string Words(const uint8_t* base, uint32_t from, uint32_t to) {
  std::string text;
  for (uint32_t a = from & ~31u; a < to; a += 32) {
    text += fmt::format("    {:08X}:", a);
    for (uint32_t k = 0; k < 32; k += 4) text += fmt::format(" {:08X}", Load(base, a + k));
    text += '\n';
  }
  return text;
}

// The blocks that the functions which led here had in hand: the recompiled code has the game's registers r14 to r31 in those
// of the processor, and each function saves the ones it needs on the stack.
std::string Held(const uint8_t* base) {
  std::string text;
#if defined(__aarch64__)
  const uint64_t* const here = static_cast<const uint64_t*>(__builtin_frame_address(0));
  const uint64_t* end = here;
  for (int i = 0; i < 7; ++i) {
    const uint64_t* const next = reinterpret_cast<const uint64_t*>(end[0]);
    if (next <= end || next - end > 8192 || (reinterpret_cast<uint64_t>(next) & 7)) break;
    end = next;
  }
  uint32_t seen[16], count = 0;
  for (const uint64_t* p = here; p < end && count < 16; ++p) {
    const uint64_t host = reinterpret_cast<uint64_t>(base);
    const uint64_t v = *p >= host && *p - host <= 0xFFFFFFFFu ? *p - host : *p;
    if (v >> 32 || !Plausible(uint32_t(v))) continue;
    const tree::Block b = BlockOf(base, uint32_t(v));
    if (!b.known || std::find(seen, seen + count, b.start) != seen + count) continue;
    seen[count++] = b.start;
    text += AboutBlock(base, "in hand:", uint32_t(v)) + Words(base, b.start, b.start + std::min(b.size, 192u));
  }
#endif
  return text;
}

// The first few cases, with all that can be known about them.
void Report(const PPCContext& ctx, const uint8_t* base, const char* what, uint32_t address, uint32_t bytes, uint32_t other = 0) {
  if (g_reports.fetch_add(1) >= kMostReports) return;
  static std::mutex mutex;
  const std::lock_guard lock(mutex);
  Event now;
  Note(now, address, bytes);
  std::string text = fmt::format("==== {} ====\nframe {}: {:08X} (as a number {}), {} bytes; by", what, now.frame, address,
                                 std::bit_cast<float>(address), bytes);
  for (const uint32_t c : now.calls) text += fmt::format(" {:x}", c);
  REXLOG_ERROR("[memory] {}", text);
  text += '\n' + AboutBlock(base, "it is in", address);
  if (other) text += AboutBlock(base, "the other one", other);
  // A free block has the next free one at +0 and how many follow at +4. Who still writes there after it was freed (a count of
  // users, often at +4) makes the allocator give the block's neighbours: so who had those, and freed them, is told too.
  if (const tree::Block b = BlockOf(base, address); b.known && b.size <= 32768)
    for (int k = -3; k <= 3; ++k)
      if (const uint32_t a = b.start + uint32_t(k) * b.size; k && a >> 16 == address >> 16) text += AboutBlock(base, "beside it", a);
  if (const uint32_t object = g_deleting.load(std::memory_order_relaxed); object && BlockOf(base, object).known) {
    const tree::Block b = BlockOf(base, object);
    const uint32_t end = b.start + std::min(b.size, 4096u);
    text += fmt::format("  while the game deletes {} {} ({:08X})\n", KindOf(base, object), NameOf(base, object), object) +
            AboutBlock(base, "its memory", object);
    for (uint32_t a = object; a < end; a += 4)
      if (Load(base, a) == address) text += fmt::format("  the address is in it at +{}\n", a - object);
    for (uint32_t a = b.start; (a = g_in_use.First(a + 4, end));) text += AboutBlock(base, "another block begins inside it,", a);
    text += Words(base, b.start, end);
  }
  text += fmt::format("  r1 {:08X}, r3-r10:", ctx.r1.u32);
  for (const PPCRegister* one : {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10})
    text += fmt::format(" {:08X}", one->u32);
  text += '\n' + Held(base);
  text += '\n';
#if REX_PLATFORM_SWITCH
  RexSwitchEnsureLogDir();
  const std::string path = std::string(RexSwitchLogDir()) + "rex_memory.log";
  if (std::FILE* const file = std::fopen(path.c_str(), "a")) {
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
  }
#else
  std::fputs(text.c_str(), stderr);
#endif
}

bool Refusing() { return g_refused.fetch_add(1, std::memory_order_relaxed) < kMostRefused; }
bool On() {
  static const bool on = REXCVAR_GET(me2nx_memory_guard);
  return on;
}

// What the allocator gave, for a call with (bytes, second). A block that is in use, or that reaches into one, stays where it is
// and is never used again: the next one is asked for. After a few of these a larger one, as the list of that size is broken.
// `filled`: Realloc has copied the old memory into the block already.
void Given(PPCContext& ctx, uint8_t* base, PPCFunc* function, uint32_t allocator, uint32_t bytes, uint64_t second,
           bool filled = false) {
  const uint32_t given = ctx.r3.u32;
  for (int tries = 0; tries < 8; ++tries) {
    const uint32_t address = ctx.r3.u32;
    if (!address) return;
    const bool first = g_in_use.Take(address);
    const uint32_t inside = first ? g_in_use.First(address + 4, address + bytes) : 0;
    if (first && !inside) {
      if (filled && address != given) std::memmove(base + address, base + given, bytes);
      Note(g_given.Of(address), address, bytes);
      return;
    }
    Report(ctx, base, first ? "a block given out reaches into one in use" : "a block in use given out again", address, bytes, inside);
    if (!Refusing()) return;
    ctx.r3.u64 = allocator, ctx.r4.u64 = tries < 3 ? bytes : bytes + (bytes >> 2) * uint32_t(tries - 2) + 16, ctx.r5.u64 = second;
    function(ctx, base);
  }
}

// Whether the block may be freed.
bool MayGo(PPCContext& ctx, const uint8_t* base, uint32_t address) {
  if (g_in_use.Give(address)) {
    Note(g_freed.Of(address), address, 0);
    return true;
  }
  Report(ctx, base, "memory freed that is not in use", address, 0);
  return !Refusing();
}

#if REX_PLATFORM_SWITCH
// For a crash report: the block of an address that a register had, who was given it and who freed it. Nothing is allocated here.
void CrashMore(uint32_t address, void (*say)(const char*)) {
  char line[200];
  if (!address) {
    std::snprintf(line, sizeof(line), "being deleted: %08X; reports in rex_memory.log: %u; frame %u\n", g_deleting.load(),
                  g_reports.load(), uint32_t(g_sa2_game_frames.load()));
    return say(line);
  }
  const uint8_t* const base = RexGmBase();
  if (!base || !Plausible(address)) return;
  const tree::Block b = BlockOf(base, address);
  if (!b.known) return;
  std::snprintf(line, sizeof(line), "  block %08X of %u bytes%s\n", b.start, b.size, g_in_use.Has(b.start) ? ", in use" : ", free");
  say(line);
  for (const auto& [what, e] : {std::pair{"given out", g_given.Of(b.start)}, std::pair{"freed", g_freed.Of(b.start)}}) {
    if (e.address != b.start) continue;
    std::snprintf(line, sizeof(line), "  %s: frame %u, %u bytes, by %x %x %x %x %x\n", what, e.frame, e.bytes, e.calls[0], e.calls[1],
                  e.calls[2], e.calls[3], e.calls[4]);
    say(line);
  }
}
const bool g_crash_more = (g_rex_crash_more = &CrashMore, true);
#endif

}  // namespace
}  // namespace me2nx::memory

REX_HOOK_RAW(sub_82856BB8) {
  using namespace me2nx::memory;
  const uint32_t allocator = ctx.r3.u32, bytes = ctx.r4.u32;
  const uint64_t align = ctx.r5.u64;
  __imp__sub_82856BB8(ctx, base);
  if (On()) Given(ctx, base, __imp__sub_82856BB8, allocator, bytes, align);
}

REX_HOOK_RAW(sub_82856D10) {
  using namespace me2nx::memory;
  const uint32_t allocator = ctx.r3.u32, bytes = ctx.r4.u32;
  const uint64_t cache = ctx.r5.u64;
  __imp__sub_82856D10(ctx, base);
  if (On()) Given(ctx, base, __imp__sub_82856D10, allocator, bytes, cache);
}

REX_HOOK_RAW(sub_82856C28) {
  using namespace me2nx::memory;
  const uint32_t allocator = ctx.r3.u32, address = ctx.r4.u32, bytes = ctx.r5.u32;
  const uint64_t align = ctx.r6.u64;
  // Memory that is not in use: a new block, and nothing is copied.
  if (On() && address && !MayGo(ctx, base, address)) {
    if (!bytes) {
      ctx.r3.u64 = 0;
      return;
    }
    ctx.r4.u64 = 0;
  }
  __imp__sub_82856C28(ctx, base);
  if (On()) Given(ctx, base, __imp__sub_82856BB8, allocator, bytes, align, true);
}

REX_HOOK_RAW(sub_82856CA0) {
  using namespace me2nx::memory;
  if (On() && ctx.r4.u32 && !MayGo(ctx, base, ctx.r4.u32)) return;
  __imp__sub_82856CA0(ctx, base);
}

REX_HOOK_RAW(sub_82856D80) {
  using namespace me2nx::memory;
  if (On() && ctx.r4.u32 && !MayGo(ctx, base, ctx.r4.u32)) return;
  __imp__sub_82856D80(ctx, base);
}
