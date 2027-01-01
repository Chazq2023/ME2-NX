// ME2-NX (2027-01-01): which of the game's blocks of memory are in use, beside the game's own allocator.
//
// Twice the game crashed on memory that held something else than its owner had put there, both after the prologue: run 9 on a
// list of 69 entries at a place where the allocator only has blocks of 192 bytes or less, run 12 on an object whose text was
// "at" 0x4400FD25, a number (516.0). The allocator [GMalloc, sub_828522D0] believes every address it is told to free, and
// one wrong or second "free" gives the same memory to two owners later on. Here is a bit for each block in use, so that
//   - what is not in use is not freed (nor made larger);
//   - a block that is in use is not given out a second time;
// and the first such cases are written down with who did it (me2nx_memory_guard.cpp).
//
// No game or SDK headers: tools/tests/memory_guard builds this alone.
#pragma once

#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>

namespace me2nx::memory {

// A bit for every four bytes (the allocator has blocks of 12 bytes), for each 64 KB the first time it is needed. Any thread.
// The game's allocator locks for itself: a block's bit is taken away before it is freed and set after it was given out, so
// the thread that has the block is the only one that changes its bit.
class InUse {
  static constexpr uint32_t kWords = 65536 / 4 / 64;
  struct Page {
    std::atomic<uint64_t> word[kWords];
  };

 public:
  // False: it was in use already.
  bool Take(uint32_t address) {
    Page* const page = Of(address, true);
    if (!page) return true;
    const uint64_t bit = Bit(address);
    return !(page->word[Word(address)].fetch_or(bit, std::memory_order_acq_rel) & bit);
  }
  // False: it was not in use.
  bool Give(uint32_t address) {
    if (address & 3) return false;
    Page* const page = Of(address, false);
    if (!page) return false;
    const uint64_t bit = Bit(address);
    return page->word[Word(address)].fetch_and(~bit, std::memory_order_acq_rel) & bit;
  }
  bool Has(uint32_t address) const {
    const Page* const page = (address & 3) ? nullptr : pages_[address >> 16].load(std::memory_order_acquire);
    return page && (page->word[Word(address)].load(std::memory_order_relaxed) & Bit(address));
  }
  // The first block in use that begins in [from, to), in the 64 KB of `from`; 0: none.
  uint32_t First(uint32_t from, uint32_t to) const {
    const Page* const page = pages_[from >> 16].load(std::memory_order_acquire);
    if (!page || from >= to) return 0;
    const uint32_t begin = (from & 0xFFFF) >> 2, end = (to - 1) >> 16 != from >> 16 ? 16384 : (((to - 1) & 0xFFFF) >> 2) + 1;
    for (uint32_t w = begin >> 6; w << 6 < end; ++w) {
      uint64_t bits = page->word[w].load(std::memory_order_relaxed);
      if (w == begin >> 6) bits &= ~uint64_t(0) << (begin & 63);
      if (!bits) continue;
      const uint32_t at = (w << 6) + uint32_t(std::countr_zero(bits));
      return at < end ? (from & ~0xFFFFu) + at * 4 : 0;
    }
    return 0;
  }

 private:
  static uint32_t Word(uint32_t address) { return (address & 0xFFFF) >> 8; }
  static uint64_t Bit(uint32_t address) { return uint64_t(1) << ((address >> 2) & 63); }
  Page* Of(uint32_t address, bool make) {
    std::atomic<Page*>& at = pages_[address >> 16];
    Page* page = at.load(std::memory_order_acquire);
    if (page || !make) return page;
    Page* const made = static_cast<Page*>(std::calloc(1, sizeof(Page)));
    if (!made) return nullptr;
    if (at.compare_exchange_strong(page, made, std::memory_order_acq_rel)) return made;
    std::free(made);  // another thread was first
    return page;
  }

  std::atomic<Page*> pages_[65536] = {};
};

// The last times a block was given out, or freed, and by which calls: a place in the table for every address, where a newer one
// with the same place overwrites it. Two threads may write one at once: what is read is for a report only.
struct Event {
  uint32_t address = 0, bytes = 0, frame = 0;
  uint32_t calls[5] = {};
};
template <uint32_t kBits>
class Events {
 public:
  Event& Of(uint32_t address) { return list_[((address >> 2) * 0x9E3779B1u) >> (32 - kBits)]; }

 private:
  Event list_[1u << kBits];
};

// The object that the game deletes at the moment (me2nx_native_cpu.cpp); 0: none. For the reports.
extern std::atomic<uint32_t> g_deleting;

}  // namespace me2nx::memory
