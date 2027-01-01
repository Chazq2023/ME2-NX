// ME1-NX (2026-12-30), for Mass Effect 2 since 2026-12-31: two of Unreal's lookups, natively (me2nx_native_cpu.cpp has the
// hooks and why): the next object of a class [sub_822C1E88] and a name's number [sub_8279C5E8]. No game or SDK headers, so
// that the test (tools/tests/native_cpu) builds them alone and compares them with the game's own PowerPC code.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace me2nx {

inline uint32_t GuestU32(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
inline uint16_t GuestU16(const uint8_t* base, uint32_t a) {
  uint16_t v;
  std::memcpy(&v, base + a, 2);
  return __builtin_bswap16(v);
}
inline uint64_t GuestU64(const uint8_t* base, uint32_t a) {
  uint64_t v;
  std::memcpy(&v, base + a, 8);
  return __builtin_bswap64(v);
}

// The index of the next object after `index` that is of class `cls` (or of one made from it) and has none of the flags
// `skip`; the count when there is none. `list`, `count`: GObjObjects. The game looks at each of the 64,000 objects in
// turn and waits for the memory of each; here the ones ahead are already on their way.
inline int32_t NextObject(const uint8_t* base, uint32_t list, int32_t count, uint32_t cls, uint64_t skip, int32_t index) {
  if (!~skip) return count;  // the game takes no object at all then
  for (++index; index < count; ++index) {
    if (index + 12 < count) {
      if (const uint32_t ahead = GuestU32(base, list + uint32_t(index + 12) * 4)) {
        __builtin_prefetch(base + ahead + 8);
        if (((ahead + 8) & 63) > 16) __builtin_prefetch(base + ahead + 52);
      }
    }
    const uint32_t obj = GuestU32(base, list + uint32_t(index) * 4);
    if (!obj || (GuestU64(base, obj + 8) & skip)) continue;
    uint32_t c = GuestU32(base, obj + 52);
    while (c && c != cls) c = GuestU32(base, c + 60);
    if (c == cls) break;
  }
  return index;
}

// Unreal's name table: 4096 chains by a checksum of the name in capitals. An entry of Mass Effect 2 has its number in the
// low 25 bits of +0, with kWideName there when its text is of 16-bit characters (any above 255), the next entry at +4 and
// the text from +8, of 8-bit characters otherwise. With some 100,000 names a chain is long, and each step on it is a wait
// for memory. Entries are never removed, so where a name was found is kept.
constexpr uint32_t kNameEntries = 0x833F1E88u;  // FName::Names: the pointers to the entries, how many
constexpr uint32_t kWideName = 0x02000000u;

inline int32_t NameNumber(const uint8_t* base, uint32_t entry) { return int32_t(GuestU32(base, entry) << 7) >> 7; }

// For logs: the text of the name with this number, at most 63 characters of it.
inline std::string NameText(const uint8_t* base, uint32_t number) {
  std::string text;
  const uint32_t names = GuestU32(base, kNameEntries);
  if (!names || number >= GuestU32(base, kNameEntries + 4)) return text;
  const uint32_t entry = GuestU32(base, names + 4 * number);
  if (!entry) return text;
  const bool wide = (GuestU32(base, entry) & kWideName) != 0;
  for (uint32_t i = 0; i < 63; ++i) {
    const uint32_t c = wide ? GuestU16(base, entry + 8 + i * 2) : base[entry + 8 + i];
    if (!c) break;
    text += c < 128 ? char(c) : '?';
  }
  return text;
}

class NameLookup {
 public:
  struct Tables {
    uint32_t checksum;  // 256 words
    uint32_t chains;    // 4096 entries
  };
  enum Answer { kFound, kNotFound, kAskTheGame };

  // `number`, `split`: the game's third and fifth argument. On kFound `entry` is the name's entry and `number` the
  // number to store with it. kAskTheGame: a case left to the game's code.
  Answer Find(const uint8_t* base, const Tables& t, uint32_t text, bool split, uint32_t& number, uint32_t& entry) {
    // Most are asked for with a text of the program's own constants, the same few hundred every frame: its address is
    // enough then. (Only texts that end in no digit: `split` and `number` make no difference to those.)
    std::atomic<uint64_t>* const constant =
        text - kConstants < kConstantsSize ? &by_text_[((text >> 1) ^ (text >> 12)) & (kByText - 1)] : nullptr;
    if (constant) {
      const uint64_t k = constant->load(std::memory_order_relaxed);
      if (uint32_t(k >> 32) == text) {
        entry = uint32_t(k);
        return kFound;
      }
    }
    bool plain = false;
    const Answer answer = FindText(base, t, text, split, number, entry, plain);
    if (constant && answer == kFound && plain) constant->store(uint64_t(text) << 32 | entry, std::memory_order_relaxed);
    return answer;
  }

  // For the test, whose memory starts anew.
  void Forget() {
    for (auto& k : by_text_) k.store(0, std::memory_order_relaxed);
  }

 private:
  Answer FindText(const uint8_t* base, const Tables& t, uint32_t text, bool split, uint32_t& number, uint32_t& entry,
                  bool& plain) {
    uint16_t name[kLongest + 1];
    uint32_t length = 0;
    for (;; ++length) {
      if (length == kLongest) return kAskTheGame;
      if (!(name[length] = GuestU16(base, text + length * 2))) break;
    }
    if (!length) return kAskTheGame;
    plain = name[length - 1] < '0' || name[length - 1] > '9';
    if (split && number == 0) {
      // "Name_12" is the name "Name" with the number 12 + 1, unless the digits begin with a needless 0.
      uint32_t digits = length;
      while (digits > 0 && name[digits - 1] >= '0' && name[digits - 1] <= '9') --digits;
      const uint32_t n = length - digits;
      if (n && digits && name[digits - 1] == '_' && (name[digits] != '0' || n == 1)) {
        if (n > 9 || digits == 1) return kAskTheGame;
        uint32_t v = 0;
        for (uint32_t i = digits; i < length; ++i) v = v * 10 + (name[i] - '0');
        number = v + 1;
        length = digits - 1;
        name[length] = 0;
      }
    }
    // [sub_827A1420]. The few names with other characters than ASCII's go another way in the game's code.
    uint32_t hash = 0;
    for (uint32_t i = 0; i < length; ++i) {
      if (name[i] >= 128) return kAskTheGame;
      const uint32_t c = name[i] - 97u < 26 ? name[i] - 32u : name[i];
      hash = (hash >> 8) ^ GuestU32(base, t.checksum + ((hash ^ c) & 0xFF) * 4);
    }
    std::atomic<uint64_t>& known = known_[(hash ^ (hash >> 15)) & (kKnown - 1)];
    const uint64_t k = known.load(std::memory_order_relaxed);
    if (uint32_t(k >> 32) == hash && uint32_t(k) && Same(base, name, uint32_t(k) + 8)) {
      entry = uint32_t(k);
      return kFound;
    }
    for (uint32_t e = GuestU32(base, t.chains + (hash & 0xFFF) * 4); e; e = GuestU32(base, e + 4)) {
      if ((GuestU32(base, e) & kWideName) || !Same(base, name, e + 8)) continue;
      known.store(uint64_t(hash) << 32 | e, std::memory_order_relaxed);
      entry = e;
      return kFound;
    }
    return kNotFound;
  }

  static constexpr uint32_t kLongest = 127, kKnown = 1u << 14, kByText = 1u << 12;
  // The read-only constants of the program (from the start of the image to its code).
  static constexpr uint32_t kConstants = 0x82000000u, kConstantsSize = 0x002B0000u;

  // [sub_82D50D70]: equal but for A to Z
  static bool Same(const uint8_t* base, const uint16_t* name, uint32_t text) {
    for (;; ++name, ++text) {
      uint32_t a = *name, b = base[text];
      if (a - 65 < 26) a += 32;
      if (b - 65 < 26) b += 32;
      if (a != b) return false;
      if (!a) return true;
    }
  }

  std::atomic<uint64_t> known_[kKnown] = {};
  std::atomic<uint64_t> by_text_[kByText] = {};
};

}  // namespace me2nx
