// ME1-NX (2026-12-31): the stacks a thread was seen in over a few seconds, as one tree, small enough to be written while
// the game is played (switch_perf.cpp, RexSwitchPerfRecordStacks; read by tools/stack_tree.py).
//
// Run 26's recording took the profiler's full report: every 10 s it held the game for 80 to 140 ms (the stutters it was
// to find were its own), sampled nothing for as long as it wrote (~5 s), and the file with the whole stacks was written
// once in 36 s. A stack is a path from the thread's start; most of it is shared with the one a millisecond later.
//
// The file: records, little-endian, one after the other:
//   u32 'STK1', u32 bytes behind this field, f32 start (s since the recording began), f32 length (s), f32 frames a second,
//   u32 threads; for each: 32 bytes name, f32 CPU (% of a core), u32 samples, u32 lost (no room), u32 nodes; for each node:
//   u32 address (offset in the program, 0 = not in it), varint its number - its parent's number (nodes count from 1; the
//   root is 0), varint samples that ended there.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rex::perf {

class StackTree {
 public:
  static constexpr uint32_t kMaxNodes = 48000;

  void Begin() {
    nodes_.clear();
    nodes_.push_back({});  // the root
    table_.assign(kTable, 0);
    samples = lost = 0;
  }

  // A stack: `pc`, then the return addresses, the innermost first, `depth` of them.
  void Add(uint32_t pc, const uint32_t* frames, size_t depth) {
    uint32_t at = 0;
    while (depth-- > 0) at = Child(at, frames[depth]);
    at = Child(at, pc);
    ++nodes_[at].count;
    ++samples;
  }

  void Write(std::vector<uint8_t>& out) const {
    Put(out, samples), Put(out, lost), Put(out, uint32_t(nodes_.size() - 1));
    for (uint32_t i = 1; i < nodes_.size(); ++i) {
      Put(out, nodes_[i].address);
      Varint(out, i - nodes_[i].parent);
      Varint(out, nodes_[i].count);
    }
  }

  static void Put(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
  }
  static void Put(std::vector<uint8_t>& out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    Put(out, bits);
  }

  uint32_t samples = 0, lost = 0;

 private:
  struct Node {
    uint32_t address = 0, parent = 0, count = 0;
  };
  static constexpr uint32_t kTable = 1u << 17;

  uint32_t Child(uint32_t parent, uint32_t address) {
    uint32_t slot = uint32_t((uint64_t(parent) << 32 | address) * 0x9E3779B97F4A7C15ull >> 47);
    for (;; slot = (slot + 1) & (kTable - 1)) {
      const uint32_t i = table_[slot];
      if (!i) break;
      if (nodes_[i].parent == parent && nodes_[i].address == address) return i;
    }
    if (nodes_.size() > kMaxNodes) {  // counted for the caller then
      ++lost;
      return parent;
    }
    table_[slot] = uint32_t(nodes_.size());
    nodes_.push_back({address, parent, 0});
    return table_[slot];
  }

  static void Varint(std::vector<uint8_t>& out, uint32_t v) {
    for (; v >= 128; v >>= 7) out.push_back(uint8_t(v | 128));
    out.push_back(uint8_t(v));
  }

  std::vector<Node> nodes_;
  std::vector<uint32_t> table_;
};

}  // namespace rex::perf
