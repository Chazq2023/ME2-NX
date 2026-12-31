// ME1-NX (2026-12-31), for Mass Effect 2 since the same day: a skeleton's bones, natively: the two loops over all bones of
// all characters in the levels (me2nx_native_bones.cpp hooks the game's functions).
//
// - Compose, USkeletalMeshComponent::ComposeSkeleton's fast form (sub_8253A830, BioWare's own vector code, new in Mass
//   Effect 2): each bone's place from its own rotation, position and size (an FBoneAtom) and its parent's place. For bones
//   a controller moves (looking at someone, a foot on a stair) the game's code is called right after, as it does itself.
// - RefToLocal (sub_82555668): what the GPU gets, for each bone the skin uses: from where the vertex was modelled to where
//   the bone is.
//
// RefToLocal gives the same bits as the game's code; Compose the same numbers but for the last bit (the game multiplies by
// the size in another order; tools/tests/native_cpu). What is saved: the game's vector instructions add across a register,
// which takes several of the Switch's each, each matrix is copied twice, and every bone is waited for. Here the bones a few
// places ahead are asked for early.
#pragma once

#include <cstdint>
#include <cstring>

namespace me2nx::bones {

typedef float F4 __attribute__((vector_size(16)));
typedef uint8_t B16 __attribute__((vector_size(16)));

// USkeletalMeshComponent
constexpr uint32_t kSkeletalMesh = 496, kSpaceBases = 548, kParentComponent = 584, kParentMap = 588, kControlIndex = 660,
                   kNoControllers = 720, kLocalAtoms = 560, kVisible = 1120;
// USkeletalMesh: the bones (68 bytes each, the parent's number at +56), the reference matrices, the levels of detail
constexpr uint32_t kRefSkeleton = 124, kLodModels = 160, kRefInverse = 172;
constexpr uint32_t kBoneSize = 68, kBoneParent = 56;
// UAnimTree: the branches composed first, and for each bone whether it is of one
constexpr uint32_t kFirstBranches = 212, kIsFirst = 220;

inline uint32_t Load(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}
inline float LoadF(const uint8_t* base, uint32_t va) {
  const uint32_t v = Load(base, va);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline uint32_t Load16(const uint8_t* base, uint32_t va) { return uint32_t(base[va]) << 8 | base[va + 1]; }

inline F4 Swap(F4 v) {
  const B16 b = (B16)v;
  return (F4)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

struct Matrix {
  F4 row[4];
};

inline Matrix LoadMatrix(const uint8_t* p) {
  Matrix m;
  std::memcpy(&m, p, 64);
  for (F4& r : m.row) r = Swap(r);
  return m;
}
inline void StoreMatrix(uint8_t* p, Matrix m) {
  for (F4& r : m.row) r = Swap(r);
  std::memcpy(p, &m, 64);
}
inline Matrix Multiply(const Matrix& a, const Matrix& b) {
  Matrix m;
  for (int i = 0; i < 4; ++i) {
    const F4 r = a.row[i];
    m.row[i] = (b.row[0] * r[0] + b.row[1] * r[1]) + (b.row[2] * r[2] + b.row[3] * r[3]);
  }
  return m;
}

// FBoneAtom (rotation x y z w, position, size) as a matrix [sub_822B81F0].
inline Matrix AtomMatrix(const uint8_t* p) {
  F4 v[2];
  std::memcpy(v, p, 32);
  const F4 q = Swap(v[0]), t = Swap(v[1]);
  const float x = q[0], y = q[1], z = q[2], w = q[3], s = t[3];
  const float x2 = x * 2.0f, y2 = y * 2.0f, z2 = z * 2.0f;
  const float xx = x * x2, yy = y * y2, zz = z * z2;
  const float yz = y * z2, wx = w * x2, xy = x * y2, wz = w * z2, xz = x * z2, wy = w * y2;
  Matrix m;
  m.row[0] = F4{(1.0f - (zz + yy)) * s, (wz + xy) * s, (xz - wy) * s, 0.0f};
  m.row[1] = F4{(xy - wz) * s, (1.0f - (zz + xx)) * s, (wx + yz) * s, 0.0f};
  m.row[2] = F4{(wy + xz) * s, (yz - wx) * s, (1.0f - (yy + xx)) * s, 0.0f};
  m.row[3] = F4{t[0], t[1], t[2], 1.0f};
  return m;
}

inline void Fetch(const uint8_t* p) { __builtin_prefetch(p, 0, 3); }

// atoms: TArray<FBoneAtom>*, required: TArray<BYTE>*, the bones to do, parents first. `controlled(bone, controller)`: the
// game's code for a bone that has one. The caller has made sure of the game's own conditions for this form.
template <class Controlled>
void Compose(uint8_t* base, uint32_t component, uint32_t atoms, uint32_t required, uint32_t tree, Controlled&& controlled) {
  const uint32_t mesh = Load(base, component + kSkeletalMesh);
  const uint32_t controls = int32_t(Load(base, component + kControlIndex + 4)) > 0 ? Load(base, component + kControlIndex) : 0;
  const int32_t count = int32_t(Load(base, required + 4));
  int32_t start = 0;
  if (count > 0 && base[Load(base, required)] == 0) {
    StoreMatrix(base + Load(base, component + kSpaceBases), AtomMatrix(base + Load(base, atoms)));
    start = 1;
  }
  const uint32_t first = Load(base, tree + kIsFirst), firsts = Load(base, tree + kIsFirst + 4);
  for (int round = int32_t(Load(base, tree + kFirstBranches)) > 0 ? 1 : 0; round >= 0; --round) {
    const uint32_t list = Load(base, required), skeleton = Load(base, mesh + kRefSkeleton);
    uint32_t atom = Load(base, atoms), space = Load(base, component + kSpaceBases), visible = Load(base, component + kVisible);
    for (int32_t i = start; i < count; ++i) {
      const uint32_t bone = base[list + i];
      if (i + 5 < count) {
        const uint32_t next = base[list + i + 5];
        Fetch(base + atom + next * 32);
        Fetch(base + skeleton + next * kBoneSize + kBoneParent);
        Fetch(base + space + next * 64);
      }
      if (bone <= firsts && base[first + bone] != round) continue;  // (<=: as the game has it)
      if (!base[visible + bone]) std::memset(base + atom + bone * 32 + 28, 0, 4);  // hidden: no size
      const uint32_t parent = Load(base, skeleton + bone * kBoneSize + kBoneParent);
      StoreMatrix(base + space + bone * 64,
                  Multiply(AtomMatrix(base + atom + bone * 32), LoadMatrix(base + space + parent * 64)));
      if (controls && base[controls + bone] != 255) {
        controlled(bone, base[controls + bone]);
        atom = Load(base, atoms), space = Load(base, component + kSpaceBases), visible = Load(base, component + kVisible);
      }
    }
  }
}

// How many matrices RefToLocal's array has.
inline uint32_t RefCount(const uint8_t* base, uint32_t component) {
  return Load(base, Load(base, component + kSkeletalMesh) + kRefInverse + 4);
}

// out: the array's memory, RefCount matrices, of which those the skin of the level of detail uses are written.
inline void RefToLocal(uint8_t* base, uint32_t out, uint32_t component, uint32_t lod) {
  const uint32_t mesh = Load(base, component + kSkeletalMesh), parent = Load(base, component + kParentComponent);
  const uint32_t model = Load(base, Load(base, mesh + kLodModels) + lod * 4);
  const uint32_t list = Load(base, model + 24), inverse = Load(base, mesh + kRefInverse);
  const int32_t count = int32_t(Load(base, model + 28)), bones = int32_t(Load(base, mesh + kRefInverse + 4));
  // A head or a suit goes by the bones of the body it is on: its bone's number to the body's.
  const uint32_t map =
      parent && Load(base, component + kParentMap + 4) == Load(base, mesh + kRefSkeleton + 4) ? Load(base, component + kParentMap) : 0;
  const uint32_t from = map ? parent : component;
  const uint32_t space = Load(base, from + kSpaceBases);
  const int32_t spaces = int32_t(Load(base, from + kSpaceBases + 4));
  static const Matrix kIdentity = {{F4{1, 0, 0, 0}, F4{0, 1, 0, 0}, F4{0, 0, 1, 0}, F4{0, 0, 0, 1}}};
  for (int32_t i = 0; i < count; ++i) {
    if (i + 4 < count) {
      const uint32_t next = Load16(base, list + (i + 4) * 2);
      Fetch(base + inverse + next * 64);
      if (int32_t(next) < bones) Fetch(base + space + (map ? Load(base, map + next * 4) : next) * 64);
    }
    const uint32_t bone = Load16(base, list + i * 2);
    int32_t at = -1;
    if (int32_t(bone) < bones) at = map ? int32_t(Load(base, map + bone * 4)) : int32_t(bone);
    StoreMatrix(base + out + bone * 64,
                at >= 0 && at < spaces ? Multiply(LoadMatrix(base + inverse + bone * 64), LoadMatrix(base + space + uint32_t(at) * 64))
                                       : kIdentity);
  }
}

}  // namespace me2nx::bones
