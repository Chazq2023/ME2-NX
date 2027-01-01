// ME2-NX (2027-01-01): the world's collision tree (UE3's FPrimitiveOctree) and its repair.
//
// Every component with a collision knows the places (nodes) of the tree it is in, in a list of its own: +288 the pointers,
// +292 how many, +296 room for how many. When its area goes, the game takes the component out of each of them
// [sub_824B5010]. Run 9 crashed there, after the prologue: of the 69 entries of one list the first 24 were right and the
// next was no pointer at all, so something had written into the list's memory. Here such a list is seen before it is used.
// The entries that are right are used, and for the others the whole tree is gone through.
//
// No game or SDK headers: tools/tests/collision_tree builds this alone.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace me2nx::tree {

constexpr uint32_t kList = 288;                            // of a component
constexpr uint32_t kRoot = 4;                              // of the tree
constexpr uint32_t kChildren = 12, kNodeSize = 16;         // of a node: +0 its components, +4 how many, +8 room, +12 eight nodes
constexpr uint32_t kAllocator = 0x833C6790u;               // GMalloc: one with a lock (+4 the one inside), or that one itself
constexpr uint32_t kLockedAllocator = 0x821BD98Cu, kPlainAllocator = 0x821BD744u;  // their first words

inline uint32_t Load(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
inline void Store(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}

// Where the game's own allocations are. Nothing else is looked at: most other addresses have no memory.
inline bool Plausible(uint32_t p) { return !(p & 3) && p >= 0x10000000u && p < 0x80000000u; }

// What the game's allocator knows about an address [sub_82852970, sub_82852B48].
struct Block {
  bool known = false;   // the page is the allocator's
  bool free = false;    // the block is not given to anyone; only when `look` asks for it: that is a walk through a list
  uint32_t start = 0, size = 0;
};
inline Block BlockOf(const uint8_t* base, uint32_t address, bool look = false) {
  Block b;
  uint32_t allocator = Load(base, kAllocator);
  if (!Plausible(allocator)) return b;
  if (Load(base, allocator) == kLockedAllocator) allocator = Load(base, allocator + 4);
  if (!Plausible(allocator) || Load(base, allocator) != kPlainAllocator) return b;
  const bool small_pages = !(address & 0xC0000000u);
  const uint32_t pages = Load(base, allocator + 4 * (1026 + (address >> 23)));
  if (!Plausible(pages)) return b;
  const uint32_t page = pages + ((address >> (small_pages ? 7 : 11)) & 0xFFE0u);
  const uint32_t pool = Load(base, page + 12);
  if (!pool) return b;
  if (pool == allocator + 4084) {  // pages of its own
    b.known = true;
    b.size = Load(base, page);
    b.start = address & (small_pages ? ~0xFFFu : ~0xFFFFu);
    return b;
  }
  if (!Plausible(pool) || !(b.size = Load(base, pool + 16))) return b;
  b.known = true;
  const uint32_t first = address & ~0xFFFFu;
  b.start = first + (address - first) / b.size * b.size;
  uint32_t left = look ? 65536 / b.size : 0;
  for (uint32_t f = Load(base, page + 16); Plausible(f) && left--; f = Load(base, f))
    if (b.start >= f && b.start < f + Load(base, f + 4) * b.size) { b.free = true; break; }
  return b;
}

// A place's address as the tree makes them: eight in one allocation behind the word that says how many, or the root. Without
// what the allocator knows (`strict` off) only that it could be an address. A freed one does not begin with 8: the allocator
// writes the next free one there.
inline bool IsNode(const uint8_t* base, uint32_t root, uint32_t p, bool strict) {
  if (!Plausible(p)) return false;
  if (p == root || !strict) return true;
  const Block b = BlockOf(base, p);
  return b.known && b.size >= 132 && b.size <= 256 && p >= b.start + 4 && (p - b.start - 4) % kNodeSize == 0 && p < b.start + 132 &&
         Load(base, b.start) == 8;
}

struct List {
  uint32_t data = 0, count = 0, room = 0;
  static List Of(const uint8_t* base, uint32_t component) {
    return {Load(base, component + kList), Load(base, component + kList + 4), Load(base, component + kList + 8)};
  }
  bool Sane() const { return count <= room && room < 4096 && (!count || Plausible(data)); }
};

// The first entry that is no place of the tree, or -1. A list that cannot be read at all: 0.
inline int FirstWrong(const uint8_t* base, uint32_t root, uint32_t component, bool strict) {
  const List l = List::Of(base, component);
  if (!l.Sane()) return 0;
  for (uint32_t i = 0; i < l.count; ++i)
    if (!IsNode(base, root, Load(base, l.data + 4 * i), strict)) return int(i);
  return -1;
}

// Takes `component` out of one place, as the game does [sub_824B24E0]: the last one gets its entry.
inline bool TakeOut(uint8_t* base, uint32_t node, uint32_t component) {
  const uint32_t list = Load(base, node), count = Load(base, node + 4);
  if (!count || count > 0x100000u || !Plausible(list)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    if (Load(base, list + 4 * i) != component) continue;
    Store(base, list + 4 * i, Load(base, list + 4 * (count - 1)));
    Store(base, node + 4, count - 1);
    return true;
  }
  return false;
}

// Takes it out of `node` and everything below it; how many places it was in.
inline uint32_t TakeOutBelow(uint8_t* base, uint32_t node, uint32_t component, int depth = 0) {
  uint32_t found = TakeOut(base, node, component);
  const uint32_t children = Load(base, node + kChildren);
  if (Plausible(children) && depth < 32)
    for (uint32_t i = 0; i < 8; ++i) found += TakeOutBelow(base, children + i * kNodeSize, component, depth + 1);
  return found;
}

// For a component whose list is not right: out of the whole tree. Its list is empty then. The memory of the old list is left
// alone: whose it is now is not known.
inline uint32_t Repair(uint8_t* base, uint32_t tree, uint32_t component) {
  const uint32_t root = Load(base, tree + kRoot);
  const uint32_t found = Plausible(root) ? TakeOutBelow(base, root, component) : 0;
  for (const uint32_t o : {0u, 4u, 8u}) Store(base, component + kList + o, 0);
  return found;
}

}  // namespace me2nx::tree
