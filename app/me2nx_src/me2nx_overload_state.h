// ME2-NX (2027-01-01): me2nx_overload.h's state, of the thread that draws.
#pragma once
#include "me2nx_overload.h"

namespace me2nx::overload {
// At each Swap, by the thread that draws: how long it worked since the one before, or the renderer's thread if longer.
void Frame(double work_ms);
// 0: nothing is left out. (On that thread only, as all of this.)
float Now();
// The number of the frame, by those Swaps.
uint32_t FrameNumber();
// Whether the sizes are counted in this frame, for the log: with it on, one frame in 16.
bool Counting();
extern Sizes g_depth, g_lamps, g_dark;  // counted: objects of the depth pass; what lamps show; objects that lack one, by size
// Meshes, since the last line in the log: that a lamp could light, that it does not, and that it does in part.
extern uint32_t g_lamps_all, g_lamps_out, g_lamps_part;
}  // namespace me2nx::overload
