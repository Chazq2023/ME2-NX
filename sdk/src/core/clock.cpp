/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2019 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <algorithm>
#include <cstring>
#include <atomic>
#include <deque>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/math.h>
#include <rex/logging.h>
#include <rex/sys_counters.h>

#if !defined(__SWITCH__)
// The runtime census (sys_counters.h): off the Switch, what REX_SYS_COUNT / REX_SYS_CENSUS count into.
namespace rex::syscount {
static std::atomic<uint64_t> g_census[kCensusCount]{};

namespace {
struct ExportEntry {
  const char* name;
  std::atomic<uint64_t> count{0};
};
std::mutex g_export_mutex;
std::deque<ExportEntry>& ExportEntries() {
  static std::deque<ExportEntry> entries;  // a deque: the counters never move
  return entries;
}
}  // namespace

std::atomic<bool> g_trace_exports{false};

void TraceExport(const char* name, uint64_t n) {
  // "__imp__" + the export's name.
  const char* e = std::strncmp(name, "__imp__", 7) == 0 ? name + 7 : name;
  static const char* const kPrefixes[] = {"Xam", "XNet", "XMsg", "XContent", "XUser", "XNotify", "XOnline"};
  bool wanted = false;
  for (const char* p : kPrefixes) wanted = wanted || std::strncmp(e, p, std::strlen(p)) == 0;
  if (!wanted || (n > 40 && n % 1000 != 0)) return;
  REXLOG_INFO("[xam-trace] {} #{}", e, n);
}

std::atomic<uint64_t>* ExportCounter(const char* name) {
  std::lock_guard<std::mutex> lock(g_export_mutex);
  ExportEntry& entry = ExportEntries().emplace_back();
  entry.name = name;
  return &entry.count;
}

size_t ExportCensus(const char** names, uint64_t* counts, size_t capacity) {
  std::vector<std::pair<uint64_t, const char*>> all;
  {
    std::lock_guard<std::mutex> lock(g_export_mutex);
    for (const ExportEntry& entry : ExportEntries()) {
      const uint64_t n = entry.count.load(std::memory_order_relaxed);
      if (n) all.emplace_back(n, entry.name);
    }
  }
  std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  const size_t n = std::min(capacity, all.size());
  for (size_t i = 0; i < n; ++i) {
    names[i] = all[i].second;
    counts[i] = all[i].first;
  }
  return n;
}
void Census(unsigned id, uint64_t n) {
  if (id < kCensusCount)
    g_census[id].store(g_census[id].load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}
uint64_t CensusRead(unsigned id) {
  return id < kCensusCount ? g_census[id].load(std::memory_order_relaxed) : 0;
}

namespace {
struct Site {
  std::atomic<uint64_t> address{0}, count{0};
};
constexpr size_t kSites = size_t(1) << 16;
Site g_sites[kSites];
std::atomic<bool> g_sites_on{false};
}  // namespace

void CensusSitesEnable(bool on) {
  g_sites_on.store(on, std::memory_order_relaxed);
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#endif
void CensusSite(unsigned id) {
  Census(id, 1);
  if (!g_sites_on.load(std::memory_order_relaxed)) return;
#if defined(__clang__) || defined(__GNUC__)
  const uint64_t a = reinterpret_cast<uint64_t>(__builtin_return_address(0));
#else
  const uint64_t a = 1;
#endif
  size_t i = size_t((a * 0x9E3779B97F4A7C15ull) >> 48);
  for (size_t probe = 0; probe < 64; ++probe, i = (i + 1) & (kSites - 1)) {
    uint64_t have = g_sites[i].address.load(std::memory_order_relaxed);
    if (have == 0 && g_sites[i].address.compare_exchange_strong(have, a, std::memory_order_relaxed)) have = a;
    if (have == a) {
      g_sites[i].count.store(g_sites[i].count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
      return;
    }
  }
}

size_t CensusSites(uint64_t* addresses, uint64_t* counts, size_t capacity) {
  size_t n = 0;
  for (size_t i = 0; i < kSites; ++i) {
    const uint64_t c = g_sites[i].count.load(std::memory_order_relaxed);
    if (!c) continue;
    const uint64_t a = g_sites[i].address.load(std::memory_order_relaxed);
    // Insertion into the list sorted by count, largest first.
    size_t at = n < capacity ? n : capacity;
    while (at > 0 && counts[at - 1] < c) --at;
    if (at >= capacity) continue;
    const size_t last = n < capacity ? n : capacity - 1;
    for (size_t k = last; k > at; --k) {
      addresses[k] = addresses[k - 1];
      counts[k] = counts[k - 1];
    }
    addresses[at] = a;
    counts[at] = c;
    if (n < capacity) ++n;
  }
  return n;
}
}  // namespace rex::syscount
#endif

REXCVAR_DEFINE_BOOL(clock_no_scaling, false, "Clock",
                    "Disable clock scaling (inverted: false = scaling enabled)");

REXCVAR_DEFINE_BOOL(clock_source_raw, false, "Clock", "Use raw clock source without scaling");

REXCVAR_DEFINE_INT32(clock_max_gap_ms, 250, "Clock",
                     "Longest step of the guest clock between two reads (ms): a longer gap (the console asleep, the "
                     "HOME menu) counts as this much; 0 = the whole gap")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(clock_nonblocking, true, "Clock",
                    "UpdateGuestClock never blocks on the clock mutex: a caller that finds another thread in the "
                    "middle of an update returns that thread's published count (equivalent to waiting for it "
                    "and reading the same value, without the wait). false = the original blocking path");

namespace rex::chrono {

// Time scalar applied to all time operations.
double guest_time_scalar_ = 1.0;
// Tick frequency of guest.
uint64_t guest_tick_frequency_ = Clock::host_tick_frequency_platform();
// Base FILETIME of the guest system from app start.
uint64_t guest_system_time_base_ = Clock::QueryHostSystemTime();
// ME1-NX (2026-12-30): what the guest's clock is counted from: at host tick `host` the guest's clock was `guest`, and it
// runs num / den as fast. A game that times each of its objects reads the clock thousands of times a frame (Mass Effect:
// 2.8 % of its game thread's work, half of it this mutex and the counters), so a read takes no lock: the guest's time is
// a pure function of the host's until the anchor moves, which at most one read a millisecond does. `version` is odd while
// that happens. The anchor moves by whole multiples of den host ticks, so nothing is rounded away and no reader sees the
// clock go back.
struct TickAnchor {
  std::atomic<uint32_t> version{0};
  std::atomic<uint64_t> host{0}, guest{0}, num{1}, den{1};
};
TickAnchor anchor_;
// Whoever moves the anchor.
std::mutex tick_mutex_;

// The longest time between two moves of the anchor.
uint64_t AnchorLifeTicks() {
  static const uint64_t ticks = std::max<uint64_t>(1, Clock::QueryHostTickFrequency() / 1000);
  return ticks;
}

struct AnchorValue {
  uint64_t host, guest, num, den;
};

// False: it was being moved.
inline bool ReadAnchor(AnchorValue& a) {
  const uint32_t version = anchor_.version.load(std::memory_order_acquire);
  a.host = anchor_.host.load(std::memory_order_relaxed);
  a.guest = anchor_.guest.load(std::memory_order_relaxed);
  a.num = anchor_.num.load(std::memory_order_relaxed);
  a.den = anchor_.den.load(std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_acquire);
  return !(version & 1) && anchor_.version.load(std::memory_order_relaxed) == version;
}

// With tick_mutex_ held.
void WriteAnchor(const AnchorValue& a) {
  const uint32_t version = anchor_.version.load(std::memory_order_relaxed);
  anchor_.version.store(version + 1, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  anchor_.host.store(a.host, std::memory_order_relaxed);
  anchor_.guest.store(a.guest, std::memory_order_relaxed);
  anchor_.num.store(a.num, std::memory_order_relaxed);
  anchor_.den.store(a.den, std::memory_order_relaxed);
  anchor_.version.store(version + 2, std::memory_order_release);
}

// With tick_mutex_ held: the anchor moved to (just before) the host tick `now`; the guest's clock at `now`.
uint64_t MoveAnchor(uint64_t now) {
  AnchorValue a{anchor_.host.load(std::memory_order_relaxed), anchor_.guest.load(std::memory_order_relaxed),
                anchor_.num.load(std::memory_order_relaxed), anchor_.den.load(std::memory_order_relaxed)};
  if (now <= a.host) return a.guest;
  uint64_t delta = now - a.host;
  // ME2 (2026-10-27, from ds2-nx sdk-patches/0007): the guest never saw its console sleep. While the process is
  // suspended (Switch sleep, HOME) no thread reads the clock, so the first read after it would carry the whole nap
  // in one step, and games take that as one enormous frame (Dead Space 2's RenderWare Audio crashed within seconds
  // of waking). A running game reads the clock far more often than clock_max_gap_ms, so a longer gap is cut to it.
  static const uint64_t max_gap_ticks = [] {
    const uint64_t ms = uint64_t(std::max(0, REXCVAR_GET(clock_max_gap_ms)));
    return ms ? std::max(ms * Clock::QueryHostTickFrequency() / 1000, 2 * AnchorLifeTicks()) : 0;
  }();
  if (max_gap_ticks && delta > max_gap_ticks) {
    a.host = now - max_gap_ticks;
    delta = max_gap_ticks;
  }
  const uint64_t steps = delta / a.den;
  a.host += steps * a.den;
  a.guest += steps * a.num;
  WriteAnchor(a);
  return a.guest + (now - a.host) * a.num / a.den;
}

void RecomputeGuestTickScalar() {
  // Create a rational number with numerator (first) and denominator (second)
  auto frac = std::make_pair(guest_tick_frequency_, Clock::QueryHostTickFrequency());
  // Doing it this way ensures we don't mess up our frequency scaling and
  // precisely controls the precision the guest_time_scalar_ can have.
  if (guest_time_scalar_ > 1.0) {
    frac.first *= static_cast<uint64_t>(guest_time_scalar_ * 10.0);
    frac.second *= 10;
  } else {
    frac.first *= 10;
    frac.second *= static_cast<uint64_t>(10.0 / guest_time_scalar_);
  }
  // Keep this a rational calculation and reduce the fraction
  reduce_fraction(frac);

  std::lock_guard<std::mutex> lock(tick_mutex_);
  // What has passed until now passed at the old speed.
  const uint64_t now = Clock::QueryHostTickCount();
  const uint64_t guest = anchor_.host.load(std::memory_order_relaxed) ? MoveAnchor(now) : 0;
  WriteAnchor({now, guest, frac.first, frac.second});
}

// The guest's clock now, for all threads.
uint64_t UpdateGuestClock() {
  const uint64_t host_tick_count = Clock::QueryHostTickCount();
  AnchorValue a;
  // An anchor in time to come: this thread was put aside between the two reads, or another one was quicker.
  if (ReadAnchor(a) && (host_tick_count <= a.host || host_tick_count - a.host < AnchorLifeTicks())) {
    return host_tick_count <= a.host ? a.guest : a.guest + (host_tick_count - a.host) * a.num / a.den;
  }

  if (REXCVAR_GET(clock_no_scaling)) {
    // Nothing to update, calculate on the fly
    return host_tick_count * anchor_.num.load(std::memory_order_relaxed) / anchor_.den.load(std::memory_order_relaxed);
  }

  REX_SYS_COUNT(rex::syscount::kClockCall, 1);
  std::unique_lock<std::mutex> lock(tick_mutex_, std::defer_lock);
  if (!lock.try_lock()) {
    REX_SYS_COUNT(rex::syscount::kClockBlocked, 1);
    // Another thread is moving the anchor (a few instructions): the clock counted from where it was is the same.
    if (REXCVAR_GET(clock_nonblocking) && ReadAnchor(a) && host_tick_count > a.host &&
        host_tick_count - a.host < 16 * AnchorLifeTicks()) {
      return a.guest + (host_tick_count - a.host) * a.num / a.den;
    }
    lock.lock();
  }
  return MoveAnchor(host_tick_count);
}

// Offset of the current guest system file time relative to the guest base time.
inline uint64_t QueryGuestSystemTimeOffset() {
  if (REXCVAR_GET(clock_no_scaling)) {
    return Clock::QueryHostSystemTime() - guest_system_time_base_;
  }

  auto guest_tick_count = UpdateGuestClock();

  uint64_t numerator = 10000000;  // 100ns/10MHz resolution
  uint64_t denominator = guest_tick_frequency_;
  reduce_fraction(numerator, denominator);

  return guest_tick_count * numerator / denominator;
}

uint64_t Clock::QueryHostTickFrequency() {
#if REX_CLOCK_RAW_AVAILABLE
  if (REXCVAR_GET(clock_source_raw)) {
    return host_tick_frequency_raw();
  }
#endif
  return host_tick_frequency_platform();
}
uint64_t Clock::QueryHostTickCount() {
#if REX_CLOCK_RAW_AVAILABLE
  if (REXCVAR_GET(clock_source_raw)) {
    return host_tick_count_raw();
  }
#endif
  return host_tick_count_platform();
}

double Clock::guest_time_scalar() {
  return guest_time_scalar_;
}

void Clock::set_guest_time_scalar(double scalar) {
  if (REXCVAR_GET(clock_no_scaling)) {
    return;
  }

  guest_time_scalar_ = scalar;
  RecomputeGuestTickScalar();
}

std::pair<uint64_t, uint64_t> Clock::guest_tick_ratio() {
  std::lock_guard<std::mutex> lock(tick_mutex_);
  return {anchor_.num.load(std::memory_order_relaxed), anchor_.den.load(std::memory_order_relaxed)};
}

uint64_t Clock::guest_tick_frequency() {
  return guest_tick_frequency_;
}

void Clock::set_guest_tick_frequency(uint64_t frequency) {
  guest_tick_frequency_ = frequency;
  RecomputeGuestTickScalar();
}

// ME2 backport from the Dunwall port (2026-11-10, console: every save dated 1970-01-01): guest_system_time_base_ is
// taken by a static initialiser, before the Switch's time service is up, where gettimeofday gives 0: the guest's clock
// started at 1970-01-01 plus the uptime. A base before 2000 is anchored again, once the host clock reads a real date, so
// that the guest's time is the host's at that moment.
namespace {
constexpr uint64_t kFileTime2000 = 125911584000000000ull;  // 2000-01-01 as a FILETIME
void FixSystemTimeBase() {
  if (guest_system_time_base_ >= kFileTime2000) return;
  const uint64_t host = Clock::QueryHostSystemTime();
  if (host < kFileTime2000) return;  // still no clock
  const uint64_t offset = QueryGuestSystemTimeOffset();
  if (host <= offset) return;
  guest_system_time_base_ = host - offset;
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    REXLOG_INFO("[clock] guest system time anchored to the host clock (the base taken at start-up predated 2000)");
}
}  // namespace

uint64_t Clock::guest_system_time_base() {
  FixSystemTimeBase();
  return guest_system_time_base_;
}

void Clock::set_guest_system_time_base(uint64_t time_base) {
  guest_system_time_base_ = time_base;
}

uint64_t Clock::QueryGuestTickCount() {
  auto guest_tick_count = UpdateGuestClock();
  return guest_tick_count;
}

uint64_t Clock::QueryGuestSystemTime() {
  if (REXCVAR_GET(clock_no_scaling)) {
    return Clock::QueryHostSystemTime();
  }

  FixSystemTimeBase();
  auto guest_system_time_offset = QueryGuestSystemTimeOffset();
  return guest_system_time_base_ + guest_system_time_offset;
}

uint32_t Clock::QueryGuestUptimeMillis() {
  return static_cast<uint32_t>(std::min<uint64_t>(QueryGuestSystemTimeOffset() / 10000,
                                                  std::numeric_limits<uint32_t>::max()));
}

void Clock::SetGuestSystemTime(uint64_t system_time) {
  if (REXCVAR_GET(clock_no_scaling)) {
    // Time is fixed to host time.
    return;
  }

  // Query the filetime offset to calculate a new base time.
  auto guest_system_time_offset = QueryGuestSystemTimeOffset();
  guest_system_time_base_ = system_time - guest_system_time_offset;
}

uint32_t Clock::ScaleGuestDurationMillis(uint32_t guest_ms) {
  if (REXCVAR_GET(clock_no_scaling)) {
    return guest_ms;
  }

  constexpr uint64_t max = std::numeric_limits<uint32_t>::max();

  if (guest_ms >= max) {
    return max;
  } else if (!guest_ms) {
    return 0;
  }
  uint64_t scaled_ms =
      static_cast<uint64_t>((static_cast<uint64_t>(guest_ms) * guest_time_scalar_));
  return static_cast<uint32_t>(std::min(scaled_ms, max));
}

int64_t Clock::ScaleGuestDurationFileTime(int64_t guest_file_time) {
  if (REXCVAR_GET(clock_no_scaling)) {
    return static_cast<uint64_t>(guest_file_time);
  }

  if (!guest_file_time) {
    return 0;
  } else if (guest_file_time > 0) {
    // Absolute time.
    uint64_t guest_time = Clock::QueryGuestSystemTime();
    int64_t relative_time = guest_file_time - static_cast<int64_t>(guest_time);
    int64_t scaled_time = static_cast<int64_t>(relative_time * guest_time_scalar_);
    return static_cast<int64_t>(guest_time) + scaled_time;
  } else {
    // Relative time.
    uint64_t scaled_file_time =
        static_cast<uint64_t>((static_cast<uint64_t>(guest_file_time) * guest_time_scalar_));
    // TODO(benvanik): check for overflow?
    return scaled_file_time;
  }
}

void Clock::ScaleGuestDurationTimeval(int32_t* tv_sec, int32_t* tv_usec) {
  if (REXCVAR_GET(clock_no_scaling)) {
    return;
  }

  uint64_t scaled_sec = static_cast<uint64_t>(static_cast<uint64_t>(*tv_sec) * guest_time_scalar_);
  uint64_t scaled_usec =
      static_cast<uint64_t>(static_cast<uint64_t>(*tv_usec) * guest_time_scalar_);
  if (scaled_usec > std::numeric_limits<uint32_t>::max()) {
    uint64_t overflow_sec = scaled_usec / 1000000;
    scaled_usec -= overflow_sec * 1000000;
    scaled_sec += overflow_sec;
  }
  *tv_sec = int32_t(scaled_sec);
  *tv_usec = int32_t(scaled_usec);
}

}  // namespace rex::chrono
