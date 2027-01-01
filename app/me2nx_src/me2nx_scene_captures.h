// ME2-NX (2027-01-01): see me2nx_capture_rate.h.
#pragma once

namespace me2nx::captures {

// Each Swap, on its thread: the work of the game's frame (without the wait for its time).
void FrameWork(double work_ms);

}  // namespace me2nx::captures
