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
extern Sizes g_depth;  // counted: the objects of the depth pass, by size
}  // namespace me2nx::overload
