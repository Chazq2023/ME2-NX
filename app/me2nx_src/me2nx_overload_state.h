// ME2-NX (2027-01-01): me2nx_overload.h's state, of the thread that draws.
#pragma once
#include "me2nx_overload.h"

namespace me2nx::overload {
// At each Swap, by the thread that draws: how long it worked since the one before, or the renderer's thread if longer.
void Frame(double work_ms);
// 0: nothing is left out. (On that thread only, as all of this.)
float Now();
// Whether the sizes are counted in this frame, for the log: with it on, one frame in 16.
bool Counting();
extern Sizes g_depth, g_lamps, g_objects;     // the sizes counted
extern uint32_t g_lamps_out, g_objects_out;   // left out since the last line in the log
}  // namespace me2nx::overload
