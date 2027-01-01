// ME2-NX (2027-01-01): a stick at rest. The bypass minigame keeps the last place of the left stick that it was told, and the
// player's input [the script BioPlayerInput.PreProcessInput] tells the menus and minigames where a stick is only while it is not
// exactly 0. An Xbox 360 stick at rest never is, so "under the dead zone: 0" came every frame there; the Switch gives exactly 0,
// and the cursor went on for ever. So a stick at rest is a hair off the middle here: 1 of 32,768, far below every dead zone of
// the game (0.1 to 0.4).
#include <rex/hook.h>
#include <rex/ppc.h>

REX_EXTERN(__imp__sub_82C37790);  // XInputGetState(user, state): packet +0, buttons +4, triggers +6, sticks +8 to +15

REX_HOOK_RAW(sub_82C37790) {
  uint8_t* const state = base + ctx.r4.u32;
  __imp__sub_82C37790(ctx, base);
  if (ctx.r3.u32) return;  // no controller
  for (uint8_t* const stick : {state + 8, state + 12})
    if (!(stick[0] | stick[1] | stick[2] | stick[3])) stick[1] = 1;
}
