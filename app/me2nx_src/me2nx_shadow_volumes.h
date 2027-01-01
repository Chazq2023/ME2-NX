// ME2-NX (2026-12-31): the shadows of characters, natively (me2nx_native_shadows.cpp hooks the game's functions).
//
// Mass Effect 2 draws the shadows of its characters as volumes, which Mass Effect 1 did not. For every light and every
// character in it, each frame, the game's drawing thread bends the whole mesh with the processor (Bend), looks which of its
// triangles face the light (Facing), and makes the volume from them and from the edges between a triangle that does and one
// that does not (Volume). In the scenes with the Illusive Man that was the larger part of the ~36 ms the thread took a frame.
//
// The same results as the game's code but for the last bit of a position (tools/tests/native_cpu). What is saved: each
// number was turned to this processor's byte order and back at every step, each triangle was two calls to make room in a
// list, and the mesh was bent again for each light although nothing had moved.
#pragma once

#include <cstdint>
#include <cstring>

#include "me2nx_bones.h"

namespace me2nx::shadows {

using bones::B16;
using bones::F4;
using bones::Load;
using bones::Load16;
using bones::Matrix;
using bones::Swap;

// FStaticLODModel: the chunks (52 bytes each), the edges (16 bytes: two vertices, two triangles, the second -1 at a border),
// the triangles' vertices, how many vertices, and these
constexpr uint32_t kChunks = 12, kEdges = 92, kIndices = 104, kVertexCount = 132, kVertices = 176, kVertexSize = 180;
constexpr uint32_t kChunkSize = 52, kEdgeSize = 16;
// A chunk: its first vertex, the bones it uses, how many vertices follow one bone, how many up to four
constexpr uint32_t kFirst = 0, kChunkBones = 28, kRigid = 40, kSoft = 44;
// A vertex: its place, four bones (numbers in the chunk's list), four weights (255 = 1)
constexpr uint32_t kBones = 20, kWeights = 24;

inline F4 LoadPlace(const uint8_t* p) {
  F4 v;
  std::memcpy(&v, p, 16);  // the fourth number is whatever follows
  return Swap(v);
}
inline void StorePlace(uint8_t* p, F4 v) {
  typedef uint64_t U2 __attribute__((vector_size(16)));
  typedef uint32_t U4 __attribute__((vector_size(16)));
  v = Swap(v);
  const uint64_t xy = ((U2)v)[0];
  const uint32_t z = ((U4)v)[2];
  std::memcpy(p, &xy, 8);
  std::memcpy(p + 8, &z, 4);
}
inline F4 All(float f) { return F4{f, f, f, f}; }
template <int I>
F4 Lane(F4 v) {
  return __builtin_shufflevector(v, v, I, I, I, I);
}
inline F4 Moved(const Matrix& m, F4 x, F4 y, F4 z) { return ((z * m.row[2] + m.row[3]) + y * m.row[1]) + x * m.row[0]; }

// The places of a mesh's vertices with its bones where they are now, 12 bytes each, one after the other.
inline void Bend(const uint8_t* base, uint32_t model, const Matrix* matrices, uint32_t matrix_count, uint8_t* out) {
  const uint32_t chunks = Load(base, model + kChunks), chunk_count = Load(base, model + kChunks + 4);
  const uint32_t vertices = Load(base, model + kVertices), size = Load(base, model + kVertexSize);
  for (uint32_t c = 0; c < chunk_count; ++c) {
    const uint32_t chunk = chunks + c * kChunkSize;
    const uint32_t list = Load(base, chunk + kChunkBones), listed = Load(base, chunk + kChunkBones + 4);
    const Matrix* of[256];
    for (uint32_t i = 0; i < 256; ++i) {
      const uint32_t bone = i < listed ? Load16(base, list + 2 * i) : 0;
      of[i] = matrices + (bone < matrix_count ? bone : 0);
    }
    const uint8_t* v = base + vertices + size * Load(base, chunk + kFirst);
    const int32_t rigid = int32_t(Load(base, chunk + kRigid)), soft = int32_t(Load(base, chunk + kSoft));
    for (int32_t i = 0; i < rigid; ++i, v += size, out += 12) {
      bones::Fetch(v + 256);
      const F4 p = LoadPlace(v);
      StorePlace(out, Moved(*of[v[kBones + 3]], Lane<0>(p), Lane<1>(p), Lane<2>(p)));
    }
    for (int32_t i = 0; i < soft; ++i, v += size, out += 12) {
      bones::Fetch(v + 256);
      const F4 p = LoadPlace(v), x = Lane<0>(p), y = Lane<1>(p), z = Lane<2>(p);
      constexpr float kOne = 1.0f / 255.0f;
      const uint8_t* const b = v + kBones;
      const uint8_t* const w = v + kWeights;
      F4 sum = All(float(w[0]) * kOne) * Moved(*of[b[0]], x, y, z);
      // Most vertices follow one or two bones; what a weight of nothing adds is nothing.
      if (w[1]) sum = sum + All(float(w[1]) * kOne) * Moved(*of[b[1]], x, y, z);
      if (w[2]) sum = sum + All(float(w[2]) * kOne) * Moved(*of[b[2]], x, y, z);
      if (w[3]) sum = sum + All(float(w[3]) * kOne) * Moved(*of[b[3]], x, y, z);
      StorePlace(out, sum);
    }
  }
}

// For each triangle 1 when it looks away from the light, whose place (or direction, w = 0) is in the mesh's own space.
inline void Facing(const uint8_t* base, uint32_t model, const uint8_t* places, uint32_t size, const float light[4],
                   uint8_t* away) {
  const uint8_t* index = base + Load(base, model + kIndices);
  const int32_t count = int32_t(Load(base, model + kIndices + 4)) / 3;
  const F4 at = {light[0], light[1], light[2], light[3]}, w = All(light[3]);
  const auto place = [&](const uint8_t* i) { return LoadPlace(places + size * (uint32_t(i[0]) << 8 | i[1])); };
  for (int32_t i = 0; i < count; ++i, index += 6) {
    const F4 p0 = place(index), p1 = place(index + 2), p2 = place(index + 4);
    const F4 a = p0 - p2, b = p1 - p2, d = at - p0 * w;
    // (b x a) . d
    const F4 n = __builtin_shufflevector(b, b, 1, 2, 0, 3) * __builtin_shufflevector(a, a, 2, 0, 1, 3) -
                 __builtin_shufflevector(b, b, 2, 0, 1, 3) * __builtin_shufflevector(a, a, 1, 2, 0, 3);
    const F4 t = n * d;
    const float s = (t[0] + t[1]) + t[2];
    uint32_t bits;
    std::memcpy(&bits, &s, 4);
    away[i] = uint8_t(bits >> 31);
  }
}

// Room for the volume's vertices at most.
inline uint32_t VolumeRoom(const uint8_t* base, uint32_t model) {
  return 2 * Load(base, model + kIndices + 4) + 6 * Load(base, model + kEdges + 4);
}

// The volume's triangles, as numbers of vertices in the console's byte order: how many numbers. A vertex's second copy, which
// the vertex shader moves away from the light, is `vertices` further.
inline uint32_t Volume(const uint8_t* base, uint32_t model, const uint8_t* away, uint16_t* out) {
  const uint16_t* const start = out;
  const uint32_t vertices = Load(base, model + kVertexCount) & 0xFFFF;
  const auto far = [&](uint16_t v) { return __builtin_bswap16(uint16_t(__builtin_bswap16(v) + vertices)); };
  const uint8_t* index = base + Load(base, model + kIndices);
  const int32_t count = int32_t(Load(base, model + kIndices + 4)) / 3;
  for (int32_t i = 0; i < count; ++i, index += 6) {
    if (!away[i]) continue;
    uint16_t v[3];
    std::memcpy(v, index, 6);
    out[0] = far(v[0]), out[1] = far(v[1]), out[2] = far(v[2]);
    out[3] = v[2], out[4] = v[1], out[5] = v[0];
    out += 6;
  }
  const uint8_t* edge = base + Load(base, model + kEdges);
  const uint32_t edges = Load(base, model + kEdges + 4);
  for (uint32_t i = 0; i < edges; ++i, edge += kEdgeSize) {
    uint32_t e[4];
    std::memcpy(e, edge, 16);
    const uint32_t first = away[__builtin_bswap32(e[2])], other = e[3] == 0xFFFFFFFFu ? 0 : away[__builtin_bswap32(e[3])];
    if (first == other) continue;
    const uint16_t a = uint16_t(__builtin_bswap32(e[1 - first])), b = uint16_t(__builtin_bswap32(e[first]));
    const uint16_t near_a = __builtin_bswap16(a), near_b = __builtin_bswap16(b);
    const uint16_t far_a = __builtin_bswap16(uint16_t(a + vertices)), far_b = __builtin_bswap16(uint16_t(b + vertices));
    out[0] = near_b, out[1] = far_b, out[2] = far_a, out[3] = far_a, out[4] = near_a, out[5] = near_b;
    out += 6;
  }
  return uint32_t(out - start);
}

}  // namespace me2nx::shadows
