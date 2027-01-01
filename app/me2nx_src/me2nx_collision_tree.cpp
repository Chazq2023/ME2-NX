// ME2-NX (2027-01-01): the game's collision tree: a component whose list of places was overwritten is taken out of the whole
// tree instead of a crash (me2nx_collision_tree.h), and while a log is written the large lists are watched, to find what
// overwrites them (me2nx_collision_watch.h).
#include "me2nx_collision_tree.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/guest_write_observer.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "me2nx_collision_watch.h"
#include "me2nx_logging.h"
#include "me2nx_object_names.h"
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_repair_collision_lists, true, "ME2/CPU",
                    "A component whose list of places in the collision tree was overwritten is taken out of the whole tree; off = "
                    "the game's own code, which crashes then")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_824B4DC8);  // FPrimitiveOctree::AddPrimitive(component)
REX_EXTERN(__imp__sub_824B5010);  // FPrimitiveOctree::RemovePrimitive(component)
REX_EXTERN(__imp__sub_824B6CF8);  // FPrimitiveOctree: merges places with few components

extern "C" char _start;  // the program's first byte; the same words as in the renderer's draw.cpp, or the LTO link fails

namespace me2nx::tree {
namespace {

constexpr uint32_t kObjects = 0x833F1ECCu;  // GObjObjects: the pointers, how many
constexpr uint32_t kNumber = 4, kOuter = 40, kName = 44, kNameNumber = 48, kClass = 52;  // UObject
constexpr uint32_t kLarge = 17;      // entries; smaller lists are only looked at when they are used
constexpr size_t kMostWatched = 512;
constexpr uint32_t kMostReports = 6;

struct Watched {
  uint32_t component, kind, number;  // kind: its first word, as an object's memory can become another's
};
struct Range {
  std::atomic<uint32_t> begin{0}, end{0}, component{0};
};
std::vector<Watched> g_watched;  // the game's thread's
std::array<Range, kMostWatched> g_ranges;
std::atomic<uint32_t> g_range_count{0};
std::vector<uint16_t> g_flagged;  // the pages set in g_watched_pages
std::atomic<uint32_t> g_reports{0}, g_writes{0};
std::atomic<const void*> g_busy{nullptr};  // the context of the thread inside the tree's functions
thread_local int t_inside = 0;

std::string NameOf(const uint8_t* base, uint32_t object) {
  std::string text;
  for (int i = 0; i < 6 && Plausible(object); ++i, object = Load(base, object + kOuter)) {
    std::string name = NameText(base, Load(base, object + kName));
    if (const uint32_t n = Load(base, object + kNameNumber)) name += "_" + std::to_string(n - 1);
    text = text.empty() ? name : name + "." + text;
  }
  return text;
}
std::string KindOf(const uint8_t* base, uint32_t object) {
  const uint32_t cls = Load(base, object + kClass);
  return Plausible(cls) ? NameText(base, Load(base, cls + kName)) : "?";
}

// The calls that led here, as the crash report has them: offsets in the program.
std::string Callers() {
  std::string text;
#if defined(__aarch64__)
  const uint64_t image = reinterpret_cast<uint64_t>(&_start);
  const uint64_t* frame = static_cast<const uint64_t*>(__builtin_frame_address(0));
  for (int i = 0; i < 14 && frame; ++i) {
    const uint64_t next = frame[0], back = frame[1];
    text += fmt::format(" {:x}", back - image);
    if (next <= reinterpret_cast<uint64_t>(frame) || next - reinterpret_cast<uint64_t>(frame) > (1u << 20) || (next & 7)) break;
    frame = reinterpret_cast<const uint64_t*>(next);
  }
#endif
  return text;
}

void Words(const uint8_t* base, uint32_t from, uint32_t to, uint32_t list) {
  for (uint32_t a = from & ~31u; a < to; a += 32) {
    std::string line;
    for (uint32_t k = 0; k < 32; k += 4) line += fmt::format(" {:08X}", Load(base, a + k));
    REXLOG_ERROR("[tree]   {:08X} ({:+5d}):{}", a, int(a - list), line);
  }
}

// Everything that can be known about a list that is not right, once for each.
void Report(const uint8_t* base, uint32_t component, int wrong, const char* when) {
  if (g_reports.fetch_add(1) >= kMostReports) return;
  const List l = List::Of(base, component);
  REXLOG_ERROR("[tree] frame {}, {}: the places of {} {} ({:08X}, in the area {}) in the collision tree are wrong from entry {} "
               "on: list {:08X}, {} entries, room for {}",
               g_sa2_game_frames.load(std::memory_order_relaxed), when, KindOf(base, component), NameOf(base, component), component,
               Load(base, component + kOuter), wrong, l.data, l.count, l.room);
  if (!Plausible(l.data)) return;
  const Block b = BlockOf(base, l.data, true);
  REXLOG_ERROR("[tree]   its memory: {}, block {:08X} of {} bytes{}", b.known ? "the game's allocator's" : "not the game's allocator's",
               b.start, b.size, b.free ? ", which is FREE" : "");
  if (auto* heap = REX_KERNEL_MEMORY()->LookupHeap(l.data)) {
    rex::memory::HeapAllocationInfo info{};
    if (heap->QueryRegionInfo(l.data, &info))
      REXLOG_ERROR("[tree]   its pages: allocation {:08X}, {} bytes, state {:X}, protection {:X}", info.allocation_base,
                   info.allocation_size, info.state, info.protect);
  }
  if (!b.known) return;
  const uint32_t page = b.start & ~0xFFFFu, page_end = page + 0x10000;
  Words(base, std::max(page, b.start >= 128 ? b.start - 128 : b.start), std::min(page_end, b.start + std::min(b.size, 1024u) + 128),
        l.data);
  // Which objects have an address inside the block: its owner, and whoever else thinks so.
  const uint32_t objects = Load(base, kObjects), count = Load(base, kObjects + 4);
  uint32_t told = 0;
  for (uint32_t i = 0; i < count && told < 12 && Plausible(objects); ++i) {
    const uint32_t object = Load(base, objects + 4 * i);
    if (!Plausible(object)) continue;
    const Block o = BlockOf(base, object);
    const uint32_t size = o.known && o.start + o.size > object ? std::min(o.start + o.size - object, 2048u) : 0;
    for (uint32_t k = 0; k + 4 <= size; k += 4) {
      const uint32_t v = Load(base, object + k);
      if (v - b.start >= b.size) continue;
      REXLOG_ERROR("[tree]   {:08X} is in {} {} ({:08X}) at +{}", v, KindOf(base, object), NameOf(base, object), object, k);
      if (++told >= 12) break;
    }
  }
}

// One thread at a time is what the game's tree expects.
class Inside {
 public:
  explicit Inside(const void* context) : context_(context) {
    const void* const other = g_busy.exchange(context);
    if (other && other != context && g_reports.fetch_add(1) < kMostReports)
      REXLOG_ERROR("[tree] two threads change the collision tree at the same time; this one:{}", Callers());
    ++t_inside;
  }
  ~Inside() {
    if (--t_inside == 0) g_busy.store(nullptr);
  }

 private:
  const void* const context_;
};

// The lists are where they are now.
void Renew(const uint8_t* base) {
  for (const uint16_t page : g_flagged) g_watched_pages[page] = 0;
  g_flagged.clear();
  uint32_t n = 0;
  for (const Watched& w : g_watched) {
    const List l = List::Of(base, w.component);
    if (!l.count || !l.Sane()) continue;
    Range& r = g_ranges[n++];
    r.begin.store(l.data, std::memory_order_relaxed);
    r.end.store(l.data + 4 * l.room, std::memory_order_relaxed);
    r.component.store(w.component, std::memory_order_relaxed);
    for (uint32_t page = l.data >> 16; page <= (l.data + 4 * l.room - 1) >> 16; ++page) {
      if (!g_watched_pages[page]) g_flagged.push_back(uint16_t(page));
      g_watched_pages[page] = 1;
    }
  }
  g_range_count.store(n, std::memory_order_release);
}

void Forget(uint32_t component) {
  for (size_t i = 0; i < g_watched.size(); ++i)
    if (g_watched[i].component == component) {
      g_watched[i] = g_watched.back();
      g_watched.pop_back();
      return;
    }
}

// Whether what the allocator knows can be used to tell a place from another address: not when it disagrees with the first
// lists, which are right.
bool g_strict = true;
uint32_t g_agreed = 0;

}  // namespace

void Written(const uint8_t* base, uint32_t to, uint32_t bytes, const char* how) {
  if (t_inside) return;
  const uint32_t n = std::min<uint32_t>(g_range_count.load(std::memory_order_acquire), kMostWatched);
  for (uint32_t i = 0; i < n; ++i) {
    const Range& r = g_ranges[i];
    const uint32_t begin = r.begin.load(std::memory_order_relaxed), end = r.end.load(std::memory_order_relaxed);
    if (to >= end || to + bytes <= begin) continue;
    const uint32_t component = r.component.load(std::memory_order_relaxed);
    const List l = List::Of(base, component);
    if (l.data != begin || !l.count || to >= l.data + 4 * l.count) continue;  // it has moved since, or only its spare room
    if (g_writes.fetch_add(1) >= 20) return;
    REXLOG_ERROR("[tree] frame {}: {} of {} bytes to {:08X} writes over the list {:08X} ({} entries) of {} {}; called from:{}",
                 g_sa2_game_frames.load(std::memory_order_relaxed), how, bytes, to, l.data, l.count, KindOf(base, component),
                 NameOf(base, component), Callers());
    return;
  }
}

void Check(const uint8_t* base, const char* after) {
  const bool on = me2nx::logging::On();
  if (!on) {
    if (g_watching.exchange(false)) {
      rex::system::g_guest_write_observer.store(nullptr);
      g_watched.clear();
      Renew(base);
    }
    return;
  }
  if (!g_watching.exchange(true))
    rex::system::g_guest_write_observer.store([](uint32_t to, uint32_t bytes, const char* how) {
      OnWrite(REX_KERNEL_MEMORY()->virtual_membase(), to, bytes, how);
    });
  using Clock = std::chrono::steady_clock;
  static Clock::time_point told = Clock::now();
  static double ms = 0.0;
  static uint32_t checks = 0;
  const auto start = Clock::now();
  for (size_t i = 0; i < g_watched.size();) {
    const Watched w = g_watched[i];
    bool keep = Load(base, w.component) == w.kind && Load(base, w.component + kNumber) == w.number;
    const List l = keep ? List::Of(base, w.component) : List{};
    keep = keep && l.count;
    if (keep) {
      int wrong = l.Sane() ? -1 : 0;
      for (uint32_t k = 0; wrong < 0 && k < l.count; ++k)
        if (!Plausible(Load(base, l.data + 4 * k))) wrong = int(k);
      if (wrong >= 0) {
        Report(base, w.component, wrong, after);
        keep = false;
      }
    }
    if (keep) {
      ++i;
    } else {
      g_watched[i] = g_watched.back();
      g_watched.pop_back();
    }
  }
  Renew(base);
  ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  ++checks;
  if (start - told > std::chrono::seconds(30)) {
    REXLOG_INFO("[tree] {} large lists watched, {:.3f} ms a look ({} looks); {} wrong so far, {} written over", g_watched.size(),
                ms / checks, checks, g_reports.load(), g_writes.load());
    told = start;
    ms = 0.0;
    checks = 0;
  }
}

}  // namespace me2nx::tree

// void FPrimitiveOctree::AddPrimitive(UPrimitiveComponent*) [sub_824B4DC8]
REX_HOOK_RAW(sub_824B4DC8) {
  using namespace me2nx::tree;
  const uint32_t component = ctx.r4.u32;
  const Inside inside(&ctx);
  __imp__sub_824B4DC8(ctx, base);
  if (!g_watching.load(std::memory_order_relaxed)) return;
  Forget(component);
  if (Load(base, component + kList + 4) >= kLarge && g_watched.size() < kMostWatched)
    g_watched.push_back({component, Load(base, component), Load(base, component + kNumber)});
}

// void FPrimitiveOctree::RemovePrimitive(UPrimitiveComponent*) [sub_824B5010]
REX_HOOK_RAW(sub_824B5010) {
  using namespace me2nx::tree;
  const uint32_t tree = ctx.r3.u32, component = ctx.r4.u32;
  const Inside inside(&ctx);
  if (g_watching.load(std::memory_order_relaxed)) Forget(component);
  static const bool repair = REXCVAR_GET(me2nx_repair_collision_lists);
  if (repair) {
    const uint32_t root = Load(base, tree + kRoot);
    int wrong = FirstWrong(base, root, component, g_strict);
    if (wrong >= 0 && g_strict && g_agreed < 1000 && FirstWrong(base, root, component, false) < 0) {
      REXLOG_WARN("[tree] the allocator does not know the place {:08X}: places are only looked at roughly",
                  Load(base, Load(base, component + kList) + 4 * uint32_t(wrong)));
      g_strict = false;
      wrong = -1;
    }
    if (wrong >= 0) {
      Report(base, component, wrong, "when it was to be taken out");
      const uint32_t entries = Load(base, component + kList + 4);
      const auto start = std::chrono::steady_clock::now();
      const uint32_t found = Repair(base, tree, component);
      REXLOG_ERROR("[tree] taken out of the whole tree instead: {} places ({} entries), {:.2f} ms", found, entries,
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      return;
    }
    if (g_agreed < 1000 && Load(base, component + kList + 4) > 1) ++g_agreed;
  }
  ctx.r3.u64 = tree, ctx.r4.u64 = component;
  __imp__sub_824B5010(ctx, base);
}

// void FPrimitiveOctree: places with few components become one again [sub_824B6CF8]
REX_HOOK_RAW(sub_824B6CF8) {
  const me2nx::tree::Inside inside(&ctx);
  __imp__sub_824B6CF8(ctx, base);
}
