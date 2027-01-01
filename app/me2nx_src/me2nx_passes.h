// ME2-NX (2027-01-01): the passes of the scene that draw lists of fixed meshes, with the next ones' memory asked for ahead
// (me2nx_look_ahead.h). Used by the depth pass, the colour pass and the lamps, all on the thread that draws.
#pragma once
#include <cstdint>

#include <rex/ppc.h>

#include "me2nx_look_ahead.h"

namespace me2nx::ahead {

enum Which : uint32_t { kDepth, kColour, kLamps, kPasses };

// An empty list for a pass that begins; null when switched off.
LookAhead* Begin();
// Draws the pass with the game's function. `list` may be null.
void Draw(LookAhead* list, Which which, PPCContext& ctx, uint8_t* base, void (*pass)(PPCContext&, uint8_t*));
// The material that is set now is one whose notes are to be written anew: where to; else null.
Notes* Writing();

// A list of materials in the scene, each with the meshes to draw: an array of links; in each, for a group of 12 bytes each,
// +`numbers` the array of the meshes' places among the link's entries and +`numbers` + 4 how many, +`entries` the entries.
struct MeshList {
  uint32_t links, entries, numbers, size;
  Kind kind;
};
// For each mesh of `list`, in the order the game draws them: each(the entry, the link). The memory for it is asked for ahead.
template <typename Each>
void ForEach(const uint8_t* base, const MeshList& list, Each&& each) {
  const uint32_t links = Load(base, list.links), count = Load(base, list.links + 4);
  constexpr uint32_t kFar = 8, kNear = 4;
  const auto far = [&](uint32_t i) {
    if (i < count) {
      const uint32_t link = Load(base, links + 4 * i);
      Ask(base, link + list.numbers, 8), Ask(base, link + list.entries);
    }
  };
  const auto near = [&](uint32_t i) {
    if (i < count) {
      const uint32_t link = Load(base, links + 4 * i);
      if (Load(base, link + list.numbers + 4)) Ask(base, Load(base, link + list.numbers));
    }
  };
  for (uint32_t i = 0; i < kFar; ++i) far(i);
  for (uint32_t i = 0; i < kNear; ++i) near(i);
  for (uint32_t i = 0; i < count; ++i) {
    far(i + kFar), near(i + kNear);
    const uint32_t link = Load(base, links + 4 * i), meshes = Load(base, link + list.numbers + 4);
    if (!meshes || int32_t(meshes) < 0) continue;
    const uint32_t numbers = Load(base, link + list.numbers), entries = Load(base, link + list.entries);
    for (uint32_t k = 0; k < meshes; ++k) each(entries + Load(base, numbers + 4 * k) * list.size, link);
  }
}

}  // namespace me2nx::ahead
