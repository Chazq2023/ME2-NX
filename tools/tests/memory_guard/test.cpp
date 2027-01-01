// The record of the blocks in use (app/me2nx_src/me2nx_memory_guard.h), alone and with several threads:
// c++ -std=c++20 -O1 -fsanitize=thread -I app/me2nx_src test.cpp
#include <cstdio>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

#include "me2nx_memory_guard.h"
using namespace me2nx::memory;

int bad = 0;
#define IS(got, want) Is(#got, int64_t(got), int64_t(want), __LINE__)
void Is(const char* what, int64_t got, int64_t want, int line) {
  if (got != want) ++bad, std::printf("WRONG line %d: %s is %lld, not %lld\n", line, what, (long long)got, (long long)want);
}

InUse use;
Events<10> events;

int main() {
  // One block, its neighbours, and addresses that no block has.
  IS(use.Has(0x50000100), false);
  IS(use.Give(0x50000100), false);
  IS(use.Take(0x50000100), true);
  IS(use.Take(0x50000100), false);
  IS(use.Has(0x50000100), true);
  IS(use.Has(0x50000104), false);
  IS(use.Give(0x50000101), false);
  IS(use.Has(0x50000102), false);
  IS(use.Give(0x50000100), true);
  IS(use.Give(0x50000100), false);
  IS(use.Give(0x4400FD25), false);  // what run 12 crashed on
  // The first block in a range, against a set, at the borders of the words and of the page too.
  {
    std::mt19937 random(7);
    std::set<uint32_t> blocks;
    for (int i = 0; i < 300; ++i) {
      const uint32_t a = 0x60000000 + random() % 32768 * 4;
      IS(use.Take(a), blocks.insert(a).second);
    }
    for (const uint32_t a : {0x60000000u, 0x6000FFFCu, 0x60010000u}) use.Take(a), blocks.insert(a);
    for (int i = 0; i < 200000; ++i) {
      const uint32_t from = 0x60000000 + random() % 32768 * 4, to = from + random() % (i & 1 ? 200 : 70000);
      const auto it = blocks.lower_bound(from);
      const uint32_t want = it != blocks.end() && *it < to && *it >> 16 == from >> 16 ? *it : 0;
      IS(use.First(from, to), want);
      if (bad > 10) return 1;
    }
    for (const uint32_t a : blocks) IS(use.Give(a), true);
    IS(use.First(0x60000000, 0x60010000), 0);
  }
  // Four threads that take blocks from one allocator, as the game's do: its lock only for the allocator, none for the record.
  {
    std::mutex lock;
    std::vector<uint32_t> free;
    for (uint32_t i = 0; i < 4096; ++i) free.push_back(0x70000000 + i * 12);
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
      threads.emplace_back([&, t] {
        std::mt19937 random(t);
        std::vector<uint32_t> mine;
        for (int i = 0; i < 100000; ++i) {
          if (mine.size() < 200 && (random() & 1 || mine.empty())) {
            uint32_t a;
            {
              const std::lock_guard held(lock);
              a = free.back(), free.pop_back();
            }
            if (!use.Take(a)) ++wrong;
            mine.push_back(a);
          } else {
            const uint32_t k = random() % mine.size(), a = mine[k];
            mine[k] = mine.back(), mine.pop_back();
            if (!use.Give(a)) ++wrong;
            const std::lock_guard held(lock);
            free.push_back(a);
          }
        }
        for (const uint32_t a : mine)
          if (!use.Give(a)) ++wrong;
      });
    for (std::thread& t : threads) t.join();
    IS(wrong, 0);
    IS(use.First(0x70000000, 0x70010000), 0);
  }
  // A block freed twice by two threads at the same moment: one of them is told.
  for (int i = 0; i < 2000; ++i) {
    use.Take(0x71000000);
    std::atomic<int> gone{0};
    std::thread other([&] { gone += use.Give(0x71000000); });
    gone += use.Give(0x71000000);
    other.join();
    IS(gone, 1);
  }
  for (uint32_t a = 0x40000000; a < 0x40010000; a += 4) events.Of(a).address = a;
  IS(events.Of(0x4000FFFC).address, 0x4000FFFC);
  std::printf("%s\n", bad ? "FAILED" : "all right");
  return bad != 0;
}
