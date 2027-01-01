// ME2-NX (2027-01-01): the materials of the lamps' pass.
//
// After the scene in colour, Unreal draws each lamp's light on top: every object the lamp can reach once more, for each lamp.
// In a wide fight that is a third to a half of some 2,400 draws a frame. sub_826896E0(renderer, lamp, group) draws one lamp:
// the fixed meshes by material [sub_82346620 and sub_823266B8 for lamps with a place], then the moving objects. The fixed
// ones' materials are the same for every lamp of a kind, and are taken from the last time here (me2nx_material_memo.h).
//
// Every lamp lights everything it reaches, as in the game, however long the frames take. To leave out what a lamp adds least
// to was tried twice, and the user saw it both times:
// - by an object's size and the lamp's light (v0.1.0): a crate whose only lamp is a dim one turned black and was lit at once
//   when one came near (run 19);
// - by a lamp's part of an object's light, faded in and out over a third of a second: walls and crates got their light
//   while one looked at them (run 21: "lighting is worse").
// Whatever goes by where the player stands changes while the player walks. What a lamp does not really reach (its ball and cone
// against the object's box) the game has left out itself: 0 to 3 objects a frame (run 15).
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_material_memo.h"

REX_EXTERN(__imp__sub_82346620);
REX_EXTERN(__imp__sub_823266B8);
REX_EXTERN(__imp__sub_8269FD38);

REX_HOOK_RAW(sub_82346620) {
  const me2nx::material::MemoScope memo;
  __imp__sub_82346620(ctx, base);
}
REX_HOOK_RAW(sub_823266B8) {
  const me2nx::material::MemoScope memo;
  __imp__sub_823266B8(ctx, base);
}

// The order to draw the scene, of the game's thread to the one that draws. While it is carried out no other order is, and so no
// material changes.
REX_HOOK_RAW(sub_8269FD38) {
  const me2nx::material::MemoScene scene;
  __imp__sub_8269FD38(ctx, base);
}
