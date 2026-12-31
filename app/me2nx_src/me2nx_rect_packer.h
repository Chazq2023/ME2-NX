// ME1-NX (2026-12-30): Scaleform's rectangle packer, natively (me2nx_native_cpu.cpp has the hook and why). No game or SDK
// headers, so that the test (tools/tests/native_cpu) builds it alone and compares it with the game's own PowerPC code.
//
// The game's search [sub_82B5FE38(packer, x, y, width, height)]: the first anchor where the rectangle is free (inside
// the texture, touching none of the placed ones), moved left for as long as it stays free. It is then placed: added to
// the list [sub_82B5FCB0], the anchors under it dropped, and two new ones added [sub_82B5FD60], its lower left and upper
// right corners, each sorted in by the smaller of its coordinates.
// The game compares every anchor with every placed rectangle. When a texture is nearly full it does so for thousands of
// glyphs that no longer fit (Mass Effect's two fonts: 6,324 and 8,326 searches, 80 ms). Here:
// - the placed rectangles are also drawn into a bitmap, one bit a texel: a candidate is a look at its own rows;
// - sizes that did not fit are kept: a rectangle at least as wide and as high does not fit either. After a rectangle was
//   placed only the two new anchors can have changed that.
// The guest's two lists stay as the game's code would leave them.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace me2nx {

// A rectangle covers x1 <= x < x2, y1 <= y < y2.
struct PackRect {
  int32_t x1, x2, y1, y2;
};

class Packer {
 public:
  // `packer`: +20 / +24 / +28 the placed rectangles (address, count, room), +36 / +40 / +44 the anchors.
  // Host: void GrowRects(uint32_t count), void GrowAnchors(uint32_t count), the game's own resize of either list
  // [sub_82B5F1C0, sub_82B5F288]; void DropLastAnchor() [sub_82B5F8D8 with one left].
  template <class Host>
  bool Place(uint8_t* base, uint32_t packer, int32_t width, int32_t height, int32_t w, int32_t h, Host&& host,
             int32_t& x, int32_t& y) {
    base_ = base;
    Sync(packer, width, height);
    const bool plain = w > 0 && h > 0;
    if (plain)
      for (const Size& s : failed_)
        if (s.w <= w && s.h <= h) return false;
    PackRect r;
    if (!Find(packer, w, h, r)) {
      if (plain) {
        failed_.erase(std::remove_if(failed_.begin(), failed_.end(), [&](const Size& s) { return s.w >= w && s.h >= h; }),
                      failed_.end());
        failed_.push_back({w, h});
      }
      return false;
    }

    // The list of rectangles.
    const uint32_t count = U32(packer + 24);
    if (count + 1 > U32(packer + 28))
      host.GrowRects(count + 1);
    else
      Put(packer + 24, count + 1);
    const uint32_t at = U32(packer + 20) + count * 16;
    Put(at, uint32_t(r.x1));
    Put(at + 4, uint32_t(r.x2));
    Put(at + 8, uint32_t(r.y1));
    Put(at + 12, uint32_t(r.y2));
    Take(packer);

    // The anchors under it.
    const uint32_t anchors = U32(packer + 40), list = U32(packer + 36);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < anchors; ++i) {
      const int32_t ax = I32(list + i * 8), ay = I32(list + i * 8 + 4);
      if (ax >= r.x1 && ax < r.x2 && ay >= r.y1 && ay < r.y2) continue;
      if (kept != i) std::memcpy(base_ + list + kept * 8, base_ + list + i * 8, 8);
      ++kept;
    }
    if (kept != anchors) {
      if (kept) {
        Put(packer + 40, kept);
      } else {
        Put(packer + 40, 1);
        host.DropLastAnchor();
      }
    }
    AddAnchor(packer, r.x1, r.y2, host);
    AddAnchor(packer, r.x2, r.y1, host);
    // What did not fit before can only fit at the new ones.
    failed_.erase(std::remove_if(failed_.begin(), failed_.end(),
                                 [&](const Size& s) {
                                   return Free({r.x1, Sum(r.x1, s.w), r.y2, Sum(r.y2, s.h)}) ||
                                          Free({r.x2, Sum(r.x2, s.w), r.y1, Sum(r.y1, s.h)});
                                 }),
                  failed_.end());
    x = r.x1, y = r.y1;
    return true;
  }

 private:
  struct Size {
    int32_t w, h;
  };
  static int32_t Sum(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
  uint32_t U32(uint32_t a) const {
    uint32_t v;
    std::memcpy(&v, base_ + a, 4);
    return __builtin_bswap32(v);
  }
  int32_t I32(uint32_t a) const { return int32_t(U32(a)); }
  void Put(uint32_t a, uint32_t v) {
    v = __builtin_bswap32(v);
    std::memcpy(base_ + a, &v, 4);
  }

  // The bitmap is of this packer's list as it was after the last call. Everything that adds to the list comes through
  // Place; a list begun again is noticed by its count, and by its last rectangle.
  void Sync(uint32_t packer, int32_t width, int32_t height) {
    const uint32_t count = U32(packer + 24);
    if (packer != packer_ || width != width_ || height != height_ || count == 0 || count < drawn_ ||
        (drawn_ && std::memcmp(last_, base_ + U32(packer + 20) + (drawn_ - 1) * 16, 16) != 0)) {
      packer_ = packer;
      width_ = width;
      height_ = height;
      plain_ = width > 0 && height > 0 && width <= 8192 && height <= 8192;
      stride_ = plain_ ? (size_t(width) + 63) / 64 : 0;
      bits_.assign(stride_ * size_t(plain_ ? height : 0), 0);
      drawn_ = 0;
      failed_.clear();
    }
    if (count != drawn_) failed_.clear();
    Take(packer);
  }
  // Draws what the list has more than the bitmap.
  void Take(uint32_t packer) {
    list_ = U32(packer + 20);
    const uint32_t count = U32(packer + 24);
    if (count == drawn_) return;
    for (; drawn_ < count; ++drawn_) {
      const PackRect r = At(drawn_);
      // An empty or outlying rectangle is not the same as its texels: the list is searched then.
      if (r.x1 < 0 || r.y1 < 0 || r.x1 >= r.x2 || r.y1 >= r.y2 || r.x2 > width_ || r.y2 > height_) plain_ = false;
      if (plain_) Draw(r);
    }
    std::memcpy(last_, base_ + list_ + (count - 1) * 16, 16);
  }

  bool Find(uint32_t packer, int32_t w, int32_t h, PackRect& found) const {
    const uint32_t list = U32(packer + 36), count = U32(packer + 40);
    for (uint32_t i = 0; i < count; ++i) {
      const int32_t ax = I32(list + i * 8), ay = I32(list + i * 8 + 4);
      PackRect r{ax, Sum(ax, w), ay, Sum(ay, h)};
      if (!Free(r)) continue;
      while (r.x1 > 0) {
        const PackRect left{r.x1 - 1, Sum(r.x1 - 1, w), r.y1, r.y2};
        if (!Free(left)) break;
        r = left;
      }
      found = r;
      return true;
    }
    return false;
  }

  bool Set(int32_t x, int32_t y) const { return (bits_[size_t(y) * stride_ + (size_t(x) >> 6)] >> (x & 63)) & 1; }

  // The game's test [sub_82B5F0E8].
  bool Free(const PackRect& r) const {
    if (r.x2 > width_ || r.y2 > height_) return false;
    if (!plain_ || r.x1 < 0 || r.y1 < 0 || r.x1 >= r.x2 || r.y1 >= r.y2) {
      for (uint32_t i = 0; i < drawn_; ++i) {
        const PackRect p = At(i);
        if (r.x1 < p.x2 && r.x2 > p.x1 && r.y1 < p.y2 && r.y2 > p.y1) return false;
      }
      return true;
    }
    if (Set(r.x2 - 1, r.y1) || Set(r.x1, r.y2 - 1) || Set(r.x2 - 1, r.y2 - 1)) return false;
    const size_t first = size_t(r.x1) >> 6, last = size_t(r.x2 - 1) >> 6;
    const uint64_t head = ~0ull << (r.x1 & 63), tail = ~0ull >> (63 - ((r.x2 - 1) & 63));
    const uint64_t* row = bits_.data() + size_t(r.y1) * stride_;
    for (int32_t y = r.y1; y < r.y2; ++y, row += stride_) {
      if (first == last) {
        if (row[first] & head & tail) return false;
        continue;
      }
      uint64_t hit = (row[first] & head) | (row[last] & tail);
      for (size_t w = first + 1; w < last; ++w) hit |= row[w];
      if (hit) return false;
    }
    return true;
  }

  PackRect At(uint32_t i) const {
    const uint32_t p = list_ + i * 16;
    return {I32(p), I32(p + 4), I32(p + 8), I32(p + 12)};
  }
  void Draw(const PackRect& r) {
    const size_t first = size_t(r.x1) >> 6, last = size_t(r.x2 - 1) >> 6;
    const uint64_t head = ~0ull << (r.x1 & 63), tail = ~0ull >> (63 - ((r.x2 - 1) & 63));
    for (int32_t y = r.y1; y < r.y2; ++y) {
      uint64_t* row = bits_.data() + size_t(y) * stride_;
      if (first == last) {
        row[first] |= head & tail;
        continue;
      }
      row[first] |= head;
      for (size_t w = first + 1; w < last; ++w) row[w] = ~0ull;
      row[last] |= tail;
    }
  }

  template <class Host>
  void AddAnchor(uint32_t packer, int32_t x, int32_t y, Host&& host) {
    const uint32_t count = U32(packer + 40);
    if (count + 1 > U32(packer + 44))
      host.GrowAnchors(count + 1);
    else
      Put(packer + 40, count + 1);
    const uint32_t list = U32(packer + 36);
    const int32_t low = std::min(x, y);
    uint32_t i = count;
    for (; i > 0; --i) {
      const uint32_t before = list + (i - 1) * 8;
      if (low >= std::min(I32(before), I32(before + 4))) break;
      std::memcpy(base_ + before + 8, base_ + before, 8);
    }
    Put(list + i * 8, uint32_t(x));
    Put(list + i * 8 + 4, uint32_t(y));
  }

  uint8_t* base_ = nullptr;
  uint32_t packer_ = 0, list_ = 0, drawn_ = 0;
  int32_t width_ = 0, height_ = 0;
  size_t stride_ = 0;
  bool plain_ = false;
  uint8_t last_[16] = {};
  std::vector<uint64_t> bits_;
  std::vector<Size> failed_;
};

}  // namespace me2nx
