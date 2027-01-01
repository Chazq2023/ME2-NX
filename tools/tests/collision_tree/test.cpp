// The repair of the collision tree's lists (app/me2nx_src/me2nx_collision_tree.h) on a tree made as the game makes it, with the
// game's allocator's tables: c++ -std=c++20 -I app/me2nx_src test.cpp
#include <sys/mman.h>

#include <cstdio>
#include <random>
#include <set>
#include <vector>

#include "me2nx_collision_tree.h"
using namespace me2nx::tree;

int bad = 0;
#define IS(got, want) Is(#got, int64_t(got), int64_t(want), __LINE__)
void Is(const char* what, int64_t got, int64_t want, int line) {
  if (got != want) ++bad, std::printf("WRONG line %d: %s is %lld, not %lld\n", line, what, (long long)got, (long long)want);
}

uint8_t* base;
constexpr uint32_t kProxy = 0x41000000, kPlain = 0x41010000, kPages = 0x41100000, kPool = 0x41200000;
uint32_t next_page = 0x42000000;
struct Pool { uint32_t size, at, page = 0, used = 0; };
std::vector<Pool> pools;
// As the game's [sub_82852700]: a page of 64 KB for blocks of one size; the free ones in a list with how many follow.
uint32_t New(uint32_t bytes) {
  for (uint32_t size : {16u, 64u, 144u, 320u, 1024u}) {
    if (bytes > size) continue;
    Pool* p = nullptr;
    for (Pool& q : pools) if (q.size == size) p = &q;
    if (!p) {
      pools.push_back({size, kPool + uint32_t(pools.size()) * 32});
      p = &pools.back();
      Store(base, p->at + 16, size);
    }
    const uint32_t n = 65536 / size;
    if (!p->page || p->used == n) {
      p->page = next_page, p->used = 0, next_page += 0x10000;
      const uint32_t record = kPages + (((p->page >> 16) & 0x7FF) << 5);
      Store(base, kPlain + 4 * (1026 + (p->page >> 23)), kPages);
      Store(base, record + 12, p->at);
      Store(base, record + 16, p->page);
      Store(base, p->page, 0);
      Store(base, p->page + 4, n);
    }
    const uint32_t record = kPages + (((p->page >> 16) & 0x7FF) << 5), f = Load(base, record + 16), left = Load(base, f + 4) - 1;
    Store(base, f + 4, left);
    ++p->used;
    if (!left) Store(base, record + 16, Load(base, f));
    return f + left * size;
  }
  return 0;
}
void Free(uint32_t a) {
  const uint32_t record = kPages + (((a >> 16) & 0x7FF) << 5);
  Store(base, a, Load(base, record + 16)), Store(base, a + 4, 1), Store(base, record + 16, a);
}

std::mt19937 rng(7);
std::vector<uint32_t> leaves;
void Grow(uint32_t node, int depth) {
  Store(base, node, New(1024)), Store(base, node + 4, 0), Store(base, node + 8, 256);
  if (!depth) { leaves.push_back(node); return; }
  const uint32_t block = New(132);
  Store(base, block, 8);
  Store(base, node + kChildren, block + 4);
  for (int i = 0; i < 8; ++i) Grow(block + 4 + 16 * i, rng() % 4 ? depth - 1 : 0);
}
void Put(uint32_t component, const std::set<uint32_t>& in) {
  const uint32_t room = uint32_t(in.size() + 15) / 16 * 16, list = New(4 * room);
  uint32_t n = 0;
  for (uint32_t node : in) {
    const uint32_t c = Load(base, node + 4);
    Store(base, Load(base, node) + 4 * c, component), Store(base, node + 4, c + 1);
    Store(base, list + 4 * n++, node);
  }
  Store(base, component + kList, list), Store(base, component + kList + 4, n), Store(base, component + kList + 8, room);
}
uint32_t Times(uint32_t component) {
  uint32_t n = 0;
  for (uint32_t leaf : leaves)
    for (uint32_t i = 0; i < Load(base, leaf + 4); ++i) n += Load(base, Load(base, leaf) + 4 * i) == component;
  return n;
}

int main() {
  base = static_cast<uint8_t*>(mmap(nullptr, 4ull << 30, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
  Store(base, kAllocator, kProxy), Store(base, kProxy, kLockedAllocator), Store(base, kProxy + 4, kPlain), Store(base, kPlain, kPlainAllocator);
  const uint32_t tree = New(64), root = New(16);
  Store(base, tree + kRoot, root);
  Grow(root, 3);
  std::vector<uint32_t> all;
  for (int i = 0; i < 40; ++i) {
    std::set<uint32_t> in;
    const size_t n = i == 0 ? 69 : 1 + rng() % 20;
    while (in.size() < n) in.insert(leaves[rng() % leaves.size()]);
    all.push_back(New(1024));
    Put(all.back(), in);
  }
  for (uint32_t c : all) IS(FirstWrong(base, root, c, true), -1);
  IS(FirstWrong(base, root, all[0], false), -1);

  // Run 9's list: 69 entries, no pointer from the 25th on. It was in the crash as 43B1CFC2.
  const List l = List::Of(base, all[0]);
  IS(l.count, 69);
  Store(base, l.data + 4 * 24, 0x43B1CFC2u);
  IS(FirstWrong(base, root, all[0], true), 24);
  IS(FirstWrong(base, root, all[0], false), 24);
  // An address that could be one, but is none of the tree's: another block, the middle of a place, a freed one.
  for (const uint32_t p : {all[1], leaves[3] + 4, New(132) + 4}) {
    Store(base, l.data + 4 * 24, p);
    IS(FirstWrong(base, root, all[0], true), 24);
    IS(FirstWrong(base, root, all[0], false), -1);
  }
  const uint32_t gone = New(132);
  Store(base, gone, 8);
  IS(IsNode(base, root, gone + 4 + 16 * 7, true), 1);
  IS(IsNode(base, root, gone + 4 + 16 * 8, true), 0);
  IS(BlockOf(base, gone + 50, true).free, 0);
  Free(gone);
  IS(IsNode(base, root, gone + 4, true), 0);
  IS(BlockOf(base, gone + 50, true).free, 1);
  IS(BlockOf(base, gone + 50, true).start, gone);
  IS(BlockOf(base, 0x60000000u, true).known, 0);

  const uint32_t others = Times(all[1]);
  IS(Times(all[0]), 69);
  IS(Repair(base, tree, all[0]), 69);
  IS(Times(all[0]), 0);
  IS(Times(all[1]), others);
  IS(List::Of(base, all[0]).count, 0);
  for (size_t i = 1; i < all.size(); ++i) IS(Times(all[i]), List::Of(base, all[i]).count);
  // A list whose own head is not right.
  Store(base, all[2] + kList + 4, 0xFFFF1234u);
  IS(FirstWrong(base, root, all[2], true), 0);
  const uint32_t was = Times(all[2]);
  IS(Repair(base, tree, all[2]), was);
  IS(Times(all[2]), 0);
  std::printf(bad ? "%d wrong\n" : "all right\n", bad);
  return bad != 0;
}
