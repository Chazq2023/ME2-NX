// ME1-NX (2026-12-31): the leaves of the Citadel's bushes took 9 of the GPU's 32 ms. Unreal Engine 3 draws them twice:
// a depth pass that cuts the leaves' shape out (the pixel shader's discard), then the colour pass with the same cut,
// the depth test "at least as near" and depth writes on. A draw that discards and writes depth cannot test the depth
// before its shader, so every leaf behind another was shaded in full, though the depth of the nearest was there.
//
// The colour pass's depth write changes nothing where the depth pass drew the same triangles at the same place: the
// value is there already. This set remembers the depth pass's draws of a frame; the colour draw of one of them goes
// without the depth write, and the renderer then tests the depth first (constant 909, render/pipeline.cpp).
//
// "The same" is exact: the index range, the vertex buffer, the object's matrix (kMaskedMatrixRegister) and the depth
// target since its last clear.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>

namespace renut::gpu {

// The first of the four vertex constants with the object's matrix. ME2-NX (2026-12-31): LocalToWorld is c5-c8 in every
// mesh shader of Mass Effect 2 that has it, depth pass and colour alike (c0-c3 the view and projection, c4 the camera;
// read from the shaders' own constant tables). The others are camera-facing particles (c7-c9). Mass Effect 1 had c1-c4.
inline constexpr uint32_t kMaskedMatrixRegister = 5;

class MaskedDepthSet {
 public:
  static constexpr uint32_t kSlots = 2048;  // a power of two
  static constexpr uint32_t kMost = kSlots / 2;

  // A frame's first use forgets the last frame's draws.
  void Frame(uint64_t frame) {
    if (frame == frame_)
      return;
    frame_ = frame;
    if (count_)
      slots_.fill(0);
    count_ = 0;
  }
  bool Empty() const { return count_ == 0; }
  uint32_t Count() const { return count_; }

  // 0 is no signature. A full set takes no more: those draws keep their depth write.
  void Add(uint64_t signature) {
    if (!signature || count_ >= kMost)
      return;
    uint32_t i = Slot(signature);
    while (slots_[i] && slots_[i] != signature)
      i = (i + 1) & (kSlots - 1);
    if (!slots_[i]) {
      slots_[i] = signature;
      ++count_;
    }
  }
  bool Has(uint64_t signature) const {
    if (!signature || !count_)
      return false;
    for (uint32_t i = Slot(signature); slots_[i]; i = (i + 1) & (kSlots - 1))
      if (slots_[i] == signature)
        return true;
    return false;
  }

 private:
  static uint32_t Slot(uint64_t signature) { return uint32_t(signature >> 40) & (kSlots - 1); }
  std::array<uint64_t, kSlots> slots_{};
  uint32_t count_ = 0;
  uint64_t frame_ = UINT64_MAX;
};

inline uint64_t MaskedDepthMix(uint64_t h, uint64_t v) {
  h = (h ^ v) * 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 32);
}

// The hash of an object's matrix as the guest has it (four big-endian registers, rows with the translation in the
// last): 0 when the registers hold something else than an object's placement (their last column is not 0 0 0 1).
inline uint64_t MaskedDepthMatrix(const uint8_t *const rows[4]) {
  uint64_t h = 0x4D45314E58ull;
  for (int r = 0; r < 4; ++r) {
    uint64_t w[2];
    uint32_t last;
    std::memcpy(w, rows[r], sizeof(w));
    std::memcpy(&last, rows[r] + 12, sizeof(last));
    if constexpr (std::endian::native == std::endian::little)
      last = __builtin_bswap32(last);
    if (r < 3 ? (last & 0x7FFFFFFFu) != 0 : last != 0x3F800000u)
      return 0;
    h = MaskedDepthMix(MaskedDepthMix(h, w[0]), w[1]);
  }
  return h | 1;
}

struct MaskedDepthDraw {
  uint64_t matrix = 0;  // MaskedDepthMatrix
  uint32_t indices = 0, start_index = 0, count = 0, primitive = 0;
  int32_t base_vertex = 0;
  uint32_t vertices[2] = {};          // stream 0's words
  uint64_t target = 0, clears = 0;    // the depth target and how often it was cleared
};

inline uint64_t MaskedDepthSignature(const MaskedDepthDraw &d) {
  if (!d.matrix || !d.indices || !d.count)
    return 0;
  uint64_t h = MaskedDepthMix(d.matrix, uint64_t(d.indices) << 32 | d.start_index);
  h = MaskedDepthMix(h, uint64_t(d.count) << 32 | uint32_t(d.base_vertex));
  h = MaskedDepthMix(h, uint64_t(d.vertices[0]) << 32 | d.vertices[1]);
  h = MaskedDepthMix(h, d.target);
  h = MaskedDepthMix(h, d.clears << 8 | (d.primitive & 0xFF));
  return h | 1;
}

}  // namespace renut::gpu
