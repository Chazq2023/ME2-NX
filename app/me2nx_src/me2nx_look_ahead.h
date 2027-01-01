// ME2-NX (2027-01-01): while one object is drawn, the memory the next ones need is already on its way.
//
// Most of the time of the thread that draws goes into waiting for memory (run 11: 24 of 37 ms a frame are spent on loads).
// Each object is a chain: the pass's list names an entry, that the mesh, that the index buffer, that the buffer's Direct3D
// object; and each material some fifty cache lines more, of its textures, shaders and values. One wait of some 150 ns after
// the other, where nothing else could go on. But the lists are known before the pass begins, so the processor can be asked
// for these lines one object or a few ahead (prfm), and all of them at the same time. That changes nothing but when they come.
//
// The chain of a mesh is followed a step at each draw. What a material needs is written down when it is drawn and asked for
// by that list the next time; it is written down anew every 16 times. A list that is out of date asks for the wrong lines,
// which does no harm: asking for a line never fails.
//
// Kept free of the game's headers: tools/tests/look_ahead tests it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace me2nx::ahead {

inline uint32_t Load(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}

// Into the cache of all cores (2 MB): the small one of this core is turned over within a draw.
#ifndef ME2NX_ASK  // the test looks at what is asked for
#define ME2NX_ASK(line) __builtin_prefetch(line, 0, 2)
#endif
inline void Ask(const uint8_t* base, uint32_t va) { ME2NX_ASK(base + va); }
inline void Ask(const uint8_t* base, uint32_t from, uint32_t bytes) {
  for (uint32_t line = from & ~63u; line < from + bytes; line += 64) Ask(base, line);
}

// What a material's part of a list needed when it was last drawn.
struct alignas(64) Notes {
  static constexpr uint32_t kMost = 126, kEvery = 16;
  uint32_t of = 0;  // the FMeshDrawingPolicy's link in the scene's list
  uint16_t count = 0, uses = 0;
  uint32_t lines[kMost];

  void Line(uint32_t line) {
    for (uint32_t i = 0; i < count; ++i)
      if (lines[i] == line) return;
    if (count < kMost) lines[count++] = line;
  }
  void Note(uint32_t from, uint32_t bytes = 1) {
    if (from < 0x10000) return;  // none
    for (uint32_t line = from >> 6; line <= (from + bytes - 1) >> 6; ++line) Line(line);
  }
};
static_assert(sizeof(Notes) == 512);

// Where a list's links keep what its draws use. bound: the reference to the bound shaders. places_only: the depth pass's
// streams of the vertex factory, which have only the places of the vertices.
struct Kind {
  uint16_t bound;
  bool places_only;
};

class LookAhead {
 public:
  LookAhead() : notes_(kNotes) {}

  // Ends a pass: what is drawn from now on is not in the list.
  void Clear() { items_.clear(), at_ = 0, last_ = 0, writing_ = nullptr; }
  // An object of the pass, in the order of the draws: the list's entry (+4 the FStaticMesh) and the link it belongs to.
  void Add(uint32_t entry, uint32_t link, Kind kind) {
    items_.push_back({entry, 0, link, kind, items_.empty() || items_.back().link != link});
  }
  size_t size() const { return items_.size(); }
  bool active() const { return !items_.empty(); }

  // The pass begins.
  void Start(const uint8_t* base) {
    for (size_t i = 0; i < kEntry; ++i) Entry(base, i);
    for (size_t i = 0; i < kMesh; ++i) Mesh(base, i);
    for (size_t i = 0; i < kBuffer; ++i) Buffer(base, i);
    for (size_t i = 0; i < kObject; ++i) Object(base, i);
    for (size_t i = 0; i < kHeader; ++i) Header(base, i);
    Expect(0);
  }

  // `mesh` is drawn now; its material has been set. Meshes that are not in the list, or were left out of the draws, are fine.
  void Step(const uint8_t* base, uint32_t mesh) {
    if (items_.empty() || mesh == last_) return;  // the back of a mesh with two sides
    size_t i = at_;
    const size_t end = std::min(items_.size(), at_ + kSkip);
    while (i < end && Of(base, i) != mesh) ++i;
    if (i == end) {
      ++lost;
      return;
    }
    ++found;
    last_ = mesh;
    if (writing_ && writing_->of == items_[i].link) Describe(base, items_[i], *writing_);
    for (; at_ <= i; ++at_) {
      Entry(base, at_ + kEntry), Mesh(base, at_ + kMesh), Buffer(base, at_ + kBuffer);
      Object(base, at_ + kObject), Header(base, at_ + kHeader);
    }
    Expect(at_);
  }

  // Not null while a material is set whose notes are to be written anew.
  Notes* writing() const { return writing_; }

  uint32_t found = 0, lost = 0, written = 0, asked = 0;  // for the log

 private:
  // How many draws ahead each step of a mesh's chain is made. A draw takes some 10 us, a line less than one.
  static constexpr size_t kEntry = 6, kMesh = 5, kBuffer = 4, kObject = 3, kHeader = 2;
  static constexpr size_t kSkip = 24;    // how many in the list may turn out not to be drawn, one after the other
  static constexpr size_t kNotes = 4096;  // 2 MB

  struct Item {
    uint32_t entry, mesh, link;
    Kind kind;
    bool first;  // the first of its link: the material is set for it
  };

  static size_t Slot(uint32_t link) { return (link >> 2) * 2654435761u >> 20; }

  uint32_t Of(const uint8_t* base, size_t i) {
    Item& item = items_[i];
    if (!item.mesh) item.mesh = Load(base, item.entry + 4);
    return item.mesh;
  }
  void Entry(const uint8_t* base, size_t i) {
    if (i >= items_.size()) return;
    Ask(base, items_[i].entry);
    if (items_[i].first) {
      const uint8_t* const notes = reinterpret_cast<const uint8_t*>(&notes_[Slot(items_[i].link)]);
      for (uint32_t k = 0; k < 256; k += 64) __builtin_prefetch(notes + k, 0, 2);
    }
  }
  void Mesh(const uint8_t* base, size_t i) {
    if (i >= items_.size()) return;
    Ask(base, Of(base, i), 220);
    if (!items_[i].first) return;
    const uint32_t link = items_[i].link;
    const Notes& notes = notes_[Slot(link)];
    if (notes.of == link) {
      for (uint32_t k = 0; k < notes.count; ++k) Ask(base, notes.lines[k] << 6);
      asked += notes.count;
    } else {
      Ask(base, link, 132);
    }
  }
  // FStaticMesh: +0 its FIndexBuffer, +216 its FPrimitiveSceneInfo (+48..: where it is, how it is lit).
  void Buffer(const uint8_t* base, size_t i) {
    if (i >= items_.size()) return;
    const uint32_t mesh = items_[i].mesh;
    if (const uint32_t buffer = Load(base, mesh)) Ask(base, buffer + 20);
    if (const uint32_t object = Load(base, mesh + 216)) Ask(base, object + 48, 104);
  }
  // FIndexBuffer +20: the RHI's reference to it, +8: Direct3D's object (+24, +28: where the indices are).
  void Object(const uint8_t* base, size_t i) {
    if (i >= items_.size()) return;
    if (const uint32_t buffer = Load(base, items_[i].mesh))
      if (const uint32_t object = Load(base, buffer + 20)) Ask(base, object + 8);
  }
  void Header(const uint8_t* base, size_t i) {
    if (i >= items_.size()) return;
    if (const uint32_t buffer = Load(base, items_[i].mesh))
      if (const uint32_t object = Load(base, buffer + 20))
        if (const uint32_t header = Load(base, object + 8)) Ask(base, header + 24);
  }

  // The next to be drawn is items_[i]: are its material's notes to be written?
  void Expect(size_t i) {
    writing_ = nullptr;
    if (i >= items_.size() || !items_[i].first) return;
    const uint32_t link = items_[i].link;
    Notes& notes = notes_[Slot(link)];
    if (notes.of == link && ++notes.uses < Notes::kEvery) return;
    // The first time at a different number for each, so that they do not all fall due in one frame.
    notes.uses = notes.of == link ? 0 : uint16_t((link >> 4) % Notes::kEvery);
    notes.of = link, notes.count = 0;
    writing_ = &notes, ++written;
  }

  // What the draws of a link use besides the material (me2nx_native_material.cpp adds that). All of it has just been used.
  // The link: +8 the policy: +4 of it the vertex factory, +8 the material, +16, +20, +24 the shaders (or a lamp).
  static void Describe(const uint8_t* base, const Item& item, Notes& notes) {
    const uint32_t link = item.link, factory = Load(base, link + 12);
    notes.Note(link, 132);
    notes.Note(Load(base, link + 16), 32);
    for (uint32_t at : {24u, 28u, 32u}) notes.Note(Load(base, link + at), 208);
    if (factory) {
      // +20 the streams, 12 bytes each, and +212 how many; +216 and +408 those of the places alone.
      const uint32_t streams = factory + (item.kind.places_only ? 216 : 20), number = factory + (item.kind.places_only ? 408 : 212);
      const uint32_t count = Load(base, number);
      notes.Note(factory, 16), notes.Note(number, 4);
      for (uint32_t i = 0; i < count && i < 16; ++i) {
        const uint32_t buffer = Load(base, streams + 12 * i);
        notes.Note(streams + 12 * i, 12);
        if (!buffer) continue;
        const uint32_t object = Load(base, buffer + 20);
        notes.Note(buffer + 20, 4);
        if (!object) continue;
        notes.Note(object + 8, 4);
        if (const uint32_t header = Load(base, object + 8)) notes.Note(header + 24, 8);
      }
    }
    // The bound shaders: +0 the vertex shader's, one step further away, and +4 the pixel shader.
    const auto shader = [&](uint32_t object) {
      if (!object) return;
      notes.Note(object + 8, 4);
      if (const uint32_t d3d = Load(base, object + 8)) notes.Note(d3d, 128);
    };
    if (const uint32_t cached = Load(base, link + item.kind.bound)) notes.Note(cached, 4), shader(Load(base, cached));
    shader(Load(base, link + item.kind.bound + 4));
  }

  std::vector<Item> items_;
  std::vector<Notes> notes_;
  size_t at_ = 0;       // the next to be drawn
  uint32_t last_ = 0;   // the mesh drawn last
  Notes* writing_ = nullptr;
};

}  // namespace me2nx::ahead
