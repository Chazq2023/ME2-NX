// ME2-NX (2027-01-01): when a material's settings may be taken from the last time (me2nx_material.h, Memo). The thread that draws only.
//
// For each lamp the fixed meshes' materials are set again, with the same shader for every lamp of a kind: the same numbers
// and textures, worked out anew from some twenty places in slow memory. Within one order to draw the scene nothing of them changes.
// Only for the fixed meshes: others may use a material made on the spot, whose memory the next one gets again.
#pragma once
#include <cstdint>

namespace me2nx::material {
inline uint32_t g_scene = 0;         // the number of the order that is carried out
inline bool g_scene_on = false, g_memo_on = false;

struct MemoScene {
  MemoScene() { ++g_scene, g_scene_on = true; }
  ~MemoScene() { g_scene_on = false; }
};
struct MemoScope {
  MemoScope() { g_memo_on = g_scene_on; }
  ~MemoScope() { g_memo_on = false; }
};
}  // namespace me2nx::material
