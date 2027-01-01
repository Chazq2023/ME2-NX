// ME2-NX (2027-01-01): the sound engine's effects on the whole mix, natively: the echo of a room (Wwise's RoomVerb) and the
// limiter at the end. me2nx_native_sound.cpp hooks them.
//
// They cost the same whatever is heard, and most of it with six speakers: in run 8 they were a third of the sound thread's
// work. The game's stereo mode is no way around that: it has another echo, with fewer lines and louder in front, and speech
// sounded "through a tin can" (run 11). No game or SDK headers: tools/tests/native_ref compares these with the converted
// code of the game. The numbers may differ in the last bits (products and sums are rounded once or twice, and the sums of a
// gain's steps).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "me2nx_sound.h"

namespace me2nx::sound {

inline float LoadF(const uint8_t* base, uint32_t va) {
  const uint32_t v = Load(base, va);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void StoreF(uint8_t* base, uint32_t va, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  Store(base, va, v);
}
inline constexpr float kNoDenormal = 1e-18f;  // the game adds it and takes it away again from what it keeps
inline float Kept(float v) {
  const volatile float sum = v + kNoDenormal;
  return sum - kNoDenormal;
}
inline void Transpose(F4& a, F4& b, F4& c, F4& d) {
  const F4 ab0 = __builtin_shufflevector(a, b, 0, 4, 1, 5), ab1 = __builtin_shufflevector(a, b, 2, 6, 3, 7);
  const F4 cd0 = __builtin_shufflevector(c, d, 0, 4, 1, 5), cd1 = __builtin_shufflevector(c, d, 2, 6, 3, 7);
  a = __builtin_shufflevector(ab0, cd0, 0, 1, 4, 5), b = __builtin_shufflevector(ab0, cd0, 2, 3, 6, 7);
  c = __builtin_shufflevector(ab1, cd1, 0, 1, 4, 5), d = __builtin_shufflevector(ab1, cd1, 2, 3, 6, 7);
}

// Four long echo lines that feed each other [sub_82E86220]; `unit`: for each its length, samples and place (12 bytes each),
// then at +48 for each what its filter said last, what it takes of the line and what it keeps of itself. Adds to three
// speakers, each with other signs. The game takes one sample after the other; here four samples at once, for a line is
// always longer than that, and only the filters go one by one (the four lines side by side).
inline void EchoLines(uint8_t* base, uint32_t unit, uint32_t in, const uint32_t (&outs)[3], uint32_t frames) {
  uint32_t length[4], data[4], at[4];
  F4 last, take, keep;
  for (int i = 0; i < 4; ++i) {
    length[i] = Load(base, unit + 12 * i), data[i] = Load(base, unit + 12 * i + 4), at[i] = Load(base, unit + 12 * i + 8);
    last[i] = LoadF(base, unit + 48 + 12 * i), take[i] = LoadF(base, unit + 52 + 12 * i), keep[i] = LoadF(base, unit + 56 + 12 * i);
  }
  const uint8_t* from = base + in;
  uint8_t* to[3] = {base + outs[0], base + outs[1], base + outs[2]};
  const F4 half = All(-0.5f);
  while (frames) {
    uint32_t run = frames;
    for (int i = 0; i < 4; ++i) run = std::min(run, length[i] - at[i]);
    const auto step = [&]<int kSamples>() {
      constexpr uint32_t kBytes = 4 * kSamples;
      const auto get = [](const uint8_t* p) {
        F4 v = {};
        std::memcpy(&v, p, kBytes);
        return Swap(v);
      };
      const auto put = [](uint8_t* p, F4 v) {
        v = Swap(v);
        std::memcpy(p, &v, kBytes);
      };
      uint8_t* line[4];
      for (int i = 0; i < 4; ++i) line[i] = base + uint32_t(data[i] + 4 * at[i]), at[i] += kSamples;
      F4 a = get(line[0]), b = get(line[1]), c = get(line[2]), d = get(line[3]);
      Transpose(a, b, c, d);
      a = take * a - keep * last, last = a;
      if constexpr (kSamples == 4) {
        b = take * b - keep * a;
        c = take * c - keep * b;
        d = take * d - keep * c, last = d;
      }
      Transpose(a, b, c, d);
      const F4 x = get(from), less = a - b, more = b + a;
      const F4 back = (((d + c) + b) + a) * half;
      put(line[0], (b + back) + x), put(line[1], (c + back) + x), put(line[2], (d + back) + x), put(line[3], (a + back) + x);
      put(to[0], ((less + c) - d) + get(to[0]));
      put(to[1], ((more - c) - d) + get(to[1]));
      put(to[2], ((less - c) + d) + get(to[2]));
      from += kBytes;
      for (uint8_t*& t : to) t += kBytes;
    };
    frames -= run;
    for (; run >= 4; run -= 4) step.template operator()<4>();
    for (; run; --run) step.template operator()<1>();
    for (int i = 0; i < 4; ++i)
      if (at[i] == length[i]) at[i] = 0;
  }
  for (int i = 0; i < 4; ++i) Store(base, unit + 12 * i + 8, at[i]), StoreF(base, unit + 48 + 12 * i, Kept(last[i]));
}

// The first echoes [sub_82E85600]: the sound goes into a ring (`state`: its length, samples and place), and each side is
// the sum of what was there at up to 64 other places, each with its volume. The places go on with the ring. The game goes
// through all of them for every four samples; here each four of them through all samples, the same sums in the same order.
// False (and nothing done) for numbers that are no multiples of four, which the game never has.
inline bool FirstEchoes(uint8_t* base, uint32_t state, uint32_t in, const uint32_t (&outs)[2], uint32_t frames) {
  constexpr uint32_t kVolumes[2] = {12, 268}, kPlaces[2] = {524, 652}, kNext[2] = {780, 782}, kCount[2] = {784, 786};
  constexpr uint32_t kMost = 64;
  const uint32_t length = Load(base, state), ring = Load(base, state + 4);
  uint32_t at = Load(base, state + 8);
  const uint32_t count[2] = {Load16(base, state + kCount[0]), Load16(base, state + kCount[1])};
  if (((frames | length | at) & 3) || !count[0] || !count[1] || count[0] > 64 || count[1] > 64) return false;
  uint32_t place[2][64];
  F4 volume[2][64];
  for (int s = 0; s < 2; ++s)
    for (uint32_t i = 0; i < count[s]; ++i) {
      place[s][i] = Load16(base, state + kPlaces[s] + 2 * i);
      if (place[s][i] & 3) return false;
      volume[s][i] = All(LoadF(base, state + kVolumes[s] + 4 * i));
    }
  uint32_t next[2] = {Load16(base, state + kNext[0]), Load16(base, state + kNext[1])};  // whose place gets to the end first
  const auto sample = [&](uint32_t n) { return base + (uint32_t(ring + 4 * n) & ~15u); };
  uint32_t done = 0;
  while (done < frames) {
    uint32_t run = std::min({frames - done, length - at, 4 * kMost, length - place[0][next[0]], length - place[1][next[1]]});
    // A place a little before the ring's own is still to hear what was there before the new sound.
    for (int s = 0; s < 2; ++s)
      for (uint32_t i = 0; i < count[s]; ++i)
        if (place[s][i] > at) run = std::min(run, place[s][i] - at);
    const uint32_t blocks = run / 4;
    std::memcpy(sample(at), base + ((in + 4 * done) & ~15u), 16 * blocks);
    for (int s = 0; s < 2; ++s) {
      F4 sum[kMost];
      for (uint32_t b = 0; b < blocks; ++b) sum[b] = All(0.0f);
      uint32_t i = 0;
      for (; i + 4 <= count[s]; i += 4) {
        const uint8_t *p0 = sample(place[s][i]), *p1 = sample(place[s][i + 1]), *p2 = sample(place[s][i + 2]), *p3 = sample(place[s][i + 3]);
        const F4 v0 = volume[s][i], v1 = volume[s][i + 1], v2 = volume[s][i + 2], v3 = volume[s][i + 3];
        for (uint32_t b = 0; b < blocks; ++b) {
          F4 v = Get(p0 + 16 * b) * v0 + sum[b];
          v = Get(p1 + 16 * b) * v1 + v;
          v = Get(p2 + 16 * b) * v2 + v;
          sum[b] = Get(p3 + 16 * b) * v3 + v;
        }
      }
      for (; i < count[s]; ++i) {
        const uint8_t* p = sample(place[s][i]);
        for (uint32_t b = 0; b < blocks; ++b) sum[b] = Get(p + 16 * b) * volume[s][i] + sum[b];
      }
      uint8_t* to = base + ((outs[s] + 4 * done) & ~15u);
      for (uint32_t b = 0; b < blocks; ++b) Put(to + 16 * b, sum[b]);
    }
    done += run, at += run;
    for (int s = 0; s < 2; ++s) {
      for (uint32_t i = 0; i < count[s]; ++i) place[s][i] += run;
      if (place[s][next[s]] == length) place[s][next[s]] = 0, next[s] = (next[s] + 1) % count[s];
    }
    if (at == length) at = 0;
  }
  Store(base, state + 8, at);
  for (int s = 0; s < 2; ++s) {
    Store16(base, state + kNext[s], next[s]);
    for (uint32_t i = 0; i < count[s]; ++i) Store16(base, state + kPlaces[s] + 2 * i, place[s][i]);
  }
  return true;
}

// to[i] = to[i] * dry + a[i] * left + b[i] * right, each volume going from one value to another over `frames` samples
// [sub_82E86A78].
inline void MixEcho(uint8_t* base, uint32_t to_va, uint32_t a_va, uint32_t b_va, uint32_t frames, const float (&from)[3], const float (&until)[3]) {
  uint8_t* to = base + to_va;
  const uint8_t *a = base + a_va, *b = base + b_va;
  const bool same = from[0] == until[0] && from[1] == until[1] && from[2] == until[2];
  F4 v[3], up[3];
  float one[3];
  for (int i = 0; i < 3; ++i) {
    const float step = one[i] = same ? 0.0f : (until[i] - from[i]) / float(frames);
    v[i] = All(from[i]) + All(step) * F4{0.0f, 1.0f, 2.0f, 3.0f}, up[i] = All(step * 4.0f);
  }
  for (; frames >= 4; frames -= 4, to += 16, a += 16, b += 16) {
    Put(to, Get(b) * v[2] + (Get(to) * v[0] + Get(a) * v[1]));
    for (int i = 0; i < 3; ++i) v[i] += up[i];
  }
  float w[3] = {v[0][0], v[1][0], v[2][0]};
  for (; frames; --frames, to += 4, a += 4, b += 4) {
    StoreF(to, 0, LoadF(b, 0) * w[2] + (LoadF(to, 0) * w[0] + LoadF(a, 0) * w[1]));
    for (int i = 0; i < 3; ++i) w[i] += one[i];
  }
}

// 2 to the power of x, as the converter does the console's instruction for it.
inline float PowerOfTwo(float x) {
  const float n = std::floor(x), f = x - n;
  float p = 1.8775767e-3f;
  p = p * f + 8.9893397e-3f, p = p * f + 5.5826318e-2f, p = p * f + 2.4015361e-1f, p = p * f + 6.9315308e-1f, p = p * f + 1.0f;
  const uint32_t bits = uint32_t(int32_t(n) + 127) << 23;
  float scale;
  std::memcpy(&scale, &bits, 4);
  return p * scale;
}

// The limiter of the whole mix, six speakers [sub_82E7FF00]: what is louder than a limit is turned down, all speakers
// alike, and as the sound waits a little in `wait` the volume goes down before the loud place comes. `limiter`: +32 how long,
// +36 what it keeps (the decibels taken off, the loudest it has just heard, for how much longer that counts), +40 the
// waiting samples, +44 the place in them. `mix`: the samples, +12 from one speaker's to the next, +14 how many.
// `settings`: limit, ratio, how fast it comes and goes. The game works out the loudness in decibels for each sample, four
// times over; here when the loudest changes. Not for the first piece after a start (+64).
inline void Limit(uint8_t* base, uint32_t limiter, uint32_t mix, uint32_t settings) {
  constexpr uint32_t kSpeakers = 6;
  const uint32_t length = Load(base, limiter + 32), kept = Load(base, limiter + 36), wait = Load(base, limiter + 40);
  const uint32_t frames = Load16(base, mix + 14), apart = 4 * Load16(base, mix + 12);
  const float limit = LoadF(base, settings), ratio = LoadF(base, settings + 4);
  const float comes = LoadF(base, settings + 8), goes = LoadF(base, settings + 12), part = 1.0f / ratio - 1.0f;
  uint32_t at = Load(base, limiter + 44), left = Load(base, kept + 8);
  float off = LoadF(base, kept), loudest = LoadF(base, kept + 4), over = 0.0f, known = -1.0f;
  uint8_t* to = base + Load(base, mix);
  for (uint32_t n = 0; n < frames; ++n, to += 4) {
    uint8_t* const waiting = base + wait + 4 * kSpeakers * at;
    float old[kSpeakers], now = 0.0f;
    for (uint32_t s = 0; s < kSpeakers; ++s) {
      const float x = std::fabs(LoadF(to, s * apart));
      old[s] = LoadF(waiting, 4 * s);
      std::memcpy(waiting + 4 * s, to + s * apart, 4);
      now = x >= now ? x : now;
    }
    if (++at == length) at = 0;
    if (left && !(now > loudest)) --left;
    else loudest = now, left = length;
    if (loudest != known) {
      known = loudest;
      over = loudest > 0.0f ? std::max(std::log2(loudest) * 6.020599842071533f - limit, 0.0f) : 0.0f;
    }
    off = (over - off >= 0.0f ? comes : goes) * (off - over) + over;
    if (std::fabs(off) < 1.17549435e-38f) off = 0.0f;
    const float gain = off == 0.0f ? 1.0f : PowerOfTwo(off * part * 0.16609640419483185f);
    for (uint32_t s = 0; s < kSpeakers; ++s) StoreF(to, s * apart, old[s] * gain);
  }
  StoreF(base, kept, off), StoreF(base, kept + 4, Kept(loudest)), Store(base, kept + 8, left);
  Store(base, limiter + 44, at);
}

}  // namespace me2nx::sound
