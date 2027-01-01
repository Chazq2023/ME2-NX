// ME2-NX (2027-01-01): who writes into the lists of the collision tree (me2nx_collision_tree.h, me2nx_collision_tree.cpp).
// Only while a log is written. The game's memcpy, memmove and memset are native here (me2nx_native_cpu.cpp) and ask
// OnWrite() first; Check() looks at the lists between the parts of a frame.
#pragma once

#include <atomic>
#include <cstdint>

namespace me2nx::tree {

inline std::atomic<bool> g_watching{false};
inline uint8_t g_watched_pages[65536];  // of 64 KB: a watched list is in it. A late look at it only misses a write.

void Written(const uint8_t* base, uint32_t to, uint32_t bytes, const char* how);

inline void OnWrite(const uint8_t* base, uint32_t to, uint32_t bytes, const char* how) {
  if (!g_watching.load(std::memory_order_relaxed) || !bytes) return;
  for (uint32_t page = to >> 16, last = (to + bytes - 1) >> 16; page <= last; ++page) {
    if (!g_watched_pages[page]) continue;
    Written(base, to, bytes, how);
    return;
  }
}

// On the game's thread, between two parts of its frame.
void Check(const uint8_t* base, const char* after);

}  // namespace me2nx::tree
