// ME1-NX (2026-12-31): the game's frames, the images on their way and the screen's refresh, brought together: see
// me2nx_frame_queue.h for what for, me2nx_frame_pacing.cpp for how.
#pragma once

#include <cstdint>
#include <string>

namespace me2nx::pacing {

// The game's Swap (the thread that calls it), each one: `now` and the result in steady_clock nanoseconds. When the game
// may go on; 0: not paced here (me2nx_frame_in_hand off, or the screen's refresh is not known): the limiter's own timer.
uint64_t Release(uint64_t now);

// The display's thread, at each refresh. False: not in use, the caller keeps its own count.
bool Refresh(uint64_t now, uint64_t period);

// The renderer: the refreshes an image stays on the screen at least (the swap chain's interval).
uint32_t SwapInterval();
// Image `index` (Video::PresentCount) went to the display, after waiting `acquire_ms` for one to draw into.
void Queued(uint64_t index, double acquire_ms);
// Through with one of the game's frames.
void FrameEnded();

// The images on the screen so far, and since when the last (ns). False: not known.
bool OnScreen(uint64_t& images, uint64_t& since);

// For the log, every 10 s: how long the images were on the screen. Empty when not in use.
std::string Report();

}  // namespace me2nx::pacing
