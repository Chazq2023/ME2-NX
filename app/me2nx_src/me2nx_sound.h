// ME2-NX (2027-01-01): two inner loops of the game's sound engine (Wwise), natively; me2nx_native_sound.cpp hooks them.
//
// In a fight that thread (X82E12D80) wants most of a core: in the slow frames of run 10, 30 to 40 ms of 45. What grows with
// the number of sounds heard at once is this: each is brought to the speed it plays at (Resample) and added to what the
// speakers get, once for each of them (Mix).
//
// The game's code takes each sample's two neighbours out of memory one at a time and passes their places from vector to
// ordinary registers through memory; here both come in one load. No game or SDK headers: tools/tests/native_cpu compares
// these with the game's own code. The numbers may differ in the last bit (a product and a sum rounded once or twice).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace me2nx::sound {

typedef float F4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
typedef uint32_t U4 __attribute__((vector_size(16)));
typedef uint64_t L2 __attribute__((vector_size(16)));
typedef uint8_t B16 __attribute__((vector_size(16)));

inline uint32_t Load(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}
inline uint32_t Load16(const uint8_t* base, uint32_t va) { return uint32_t(base[va]) << 8 | base[va + 1]; }
inline void Store(uint8_t* base, uint32_t va, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}
inline void Store16(uint8_t* base, uint32_t va, uint32_t v) {
  base[va] = uint8_t(v >> 8);
  base[va + 1] = uint8_t(v);
}

inline F4 Swap(F4 v) {
  const B16 b = (B16)v;
  return (F4)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}
template <typename V>
inline V Swap16(V v) {
  const B16 b = (B16)v;
  return (V)__builtin_shufflevector(b, b, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
}
inline F4 Get(const uint8_t* p) {
  F4 v;
  std::memcpy(&v, p, 16);
  return Swap(v);
}
inline void Put(uint8_t* p, F4 v) {
  v = Swap(v);
  std::memcpy(p, &v, 16);
}
inline F4 All(float v) { return F4{v, v, v, v}; }

// to[i] += from[i] * (volume + i * step) for `frames` samples, in whole blocks of 16, one at least, as the game's
// [sub_82E40AD0].
template <bool kChanges>
inline void MixBlocks(const uint8_t* from, uint8_t* to, uint32_t blocks, float volume, float step) {
  F4 v0 = All(volume), v1 = v0, v2 = v0, v3 = v0, up = All(0.0f);
  if constexpr (kChanges) {
    v0 = F4{volume, volume + step, float(double(step) * 2.0 + volume), float(double(step) * 3.0 + volume)};
    const F4 four = All(step * 4.0f);
    v1 = v0 + four, v2 = v1 + four, v3 = v2 + four;
    up = (four + four) + (four + four);
  }
  for (; blocks; --blocks, from += 64, to += 64) {
    const F4 a = Get(from) * v0 + Get(to), b = Get(from + 16) * v1 + Get(to + 16);
    const F4 c = Get(from + 32) * v2 + Get(to + 32), d = Get(from + 48) * v3 + Get(to + 48);
    Put(to, a), Put(to + 16, b), Put(to + 32, c), Put(to + 48, d);
    if constexpr (kChanges) v0 += up, v1 += up, v2 += up, v3 += up;
  }
}
inline void Mix(uint8_t* base, uint32_t from, uint32_t to, uint32_t frames, float volume, float step) {
  if (step == 0.0f && volume == 0.0f) return;
  const uint32_t blocks = std::max((frames + 15) / 16, 1u);
  (step == 0.0f ? MixBlocks<false> : MixBlocks<true>)(base + (from & ~15u), base + (to & ~15u), blocks, volume, step);
}

// A piece of a sound of 16-bit samples at another speed [sub_82E4A188 for one channel, sub_82E4A510 for two]. `in` and
// `out`: an AkAudioBuffer (the samples, +12 the room, +14 how many there are); `state`: the last sample of the piece before
// for each channel, +24 how far in `in` and +28 in `out`, +32 the place between two samples and +36 the speed, in 65536ths.
// The new number for r3: 45 when `out` is full, 43 when more of the sound is wanted. Not for a speed of 0.
template <int kChannels>
inline uint32_t Resample(uint8_t* base, uint32_t in, uint32_t out, uint32_t frames, uint32_t state) {
  constexpr uint32_t kFrame = 2 * kChannels;
  uint32_t place = Load(base, state + 32);
  const uint32_t speed = Load(base, state + 36), have = Load16(base, in + 14), done = Load(base, state + 28);
  const uint32_t room = frames - done;
  // Sample n of this piece is at n * kFrame from here; number 0 is the last of the piece before.
  const uint32_t from = Load(base, in) + Load(base, state + 24) * kFrame - kFrame;
  uint8_t* to[2];
  to[0] = base + uint32_t(Load(base, out) + done * 4);
  to[1] = base + uint32_t(Load(base, out) + (Load16(base, out + 12) + done) * 4);

  // Value and place as the game has them outside its vector code: whole numbers up to the last step.
  const auto between = [&](int c, uint32_t a, uint32_t b) {
    const int32_t sa = int16_t(a), sb = int16_t(b);
    const float v = float(int32_t(uint32_t(sb - sa) * (place & 0xFFFF) + (a << 16))) * 0x1p-31f;
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    bits = __builtin_bswap32(bits);
    std::memcpy(to[c], &bits, 4);
    to[c] += 4;
  };
  const uint32_t first = std::min((speed - place + 0xFFFF) / speed, room);
  if (first) {
    uint32_t a[2], b[2];
    for (int c = 0; c < kChannels; ++c) a[c] = Load16(base, state + 2 * c), b[c] = Load16(base, from + kFrame + 2 * c);
    for (uint32_t i = 0; i < first; ++i, place += speed)
      for (int c = 0; c < kChannels; ++c) between(c, a[c], b[c]);
  }

  const uint32_t more = std::min(room - first, ((have << 16) - place + speed - 1) / speed);
  uint32_t left = more;
  if (left >= 4) {
    U4 places = {place, place + speed, place + 2 * speed, place + 3 * speed};
    const U4 up = {4 * speed, 4 * speed, 4 * speed, 4 * speed}, low = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    const uint8_t* const p = base + from;
    for (; left >= 4; left -= 4, place += 4 * speed, places += up) {
      const auto at = [&](uint32_t i) { return p + ((place + i * speed) >> 16) * kFrame; };
      const F4 part = __builtin_convertvector((I4)(places & low), F4) * All(0x1p-16f);
      const auto put = [&](int c, I4 a, I4 b) {
        const F4 fa = __builtin_convertvector(a, F4) * All(0x1p-15f), fb = __builtin_convertvector(b, F4) * All(0x1p-15f);
        Put(to[c], (fb - fa) * part + fa);
        to[c] += 16;
      };
      if constexpr (kChannels == 1) {
        uint32_t w[4];
        for (uint32_t i = 0; i < 4; ++i) std::memcpy(&w[i], at(i), 4);
        const I4 x = (I4)Swap16(U4{w[0], w[1], w[2], w[3]});  // a sample in the lower half, the next in the upper
        put(0, (I4)((U4)x << 16) >> 16, x >> 16);
      } else {
        uint64_t w[4];
        for (uint32_t i = 0; i < 4; ++i) std::memcpy(&w[i], at(i), 8);
        const I4 x = (I4)Swap16(L2{w[0], w[1]}), y = (I4)Swap16(L2{w[2], w[3]});
        const I4 a = __builtin_shufflevector(x, y, 0, 2, 4, 6), b = __builtin_shufflevector(x, y, 1, 3, 5, 7);
        put(0, (I4)((U4)a << 16) >> 16, (I4)((U4)b << 16) >> 16);
        put(1, a >> 16, b >> 16);
      }
    }
  }
  for (; left; --left, place += speed) {
    const uint32_t at = from + (place >> 16) * kFrame;
    for (int c = 0; c < kChannels; ++c) between(c, Load16(base, at + 2 * c), Load16(base, at + kFrame + 2 * c));
  }

  const uint32_t used = std::min(place >> 16, have), made = more + first;
  if (used)
    for (int c = 0; c < kChannels; ++c) Store16(base, state + 2 * c, Load16(base, from + used * kFrame + 2 * c));
  Store(base, state + 32, place - (used << 16));
  Store16(base, in + 14, have - used);
  Store16(base, out + 14, made + done);
  Store(base, state + 24, used == have ? 0 : Load(base, state + 24) + used);
  if (made == room) return 45;
  Store(base, state + 28, made + done);
  return 43;
}

}  // namespace me2nx::sound
