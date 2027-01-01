// Stubs for what the kept SA2 renderer code still references from the parts left out of the DAO build
// (app/CMakeLists.txt). Filled from the linker's undefined symbols, one by one; each does nothing because the feature
// behind it is SA2's and has no DAO counterpart yet. From Lazarus's me2_sa2_stubs.cpp.

#include "cpu/sa2_enhancements.h"
#include "me/sa2_api.h"

// SA2 declares this in its game-specific native module, which DAO does not link.
// The shared renderer reads it by name; without registration --sa2_cpu_verify
// was ignored and only its first-4096-use checks ran.
REXCVAR_DEFINE_BOOL(sa2_cpu_verify, false, "ME2",
                    "Check every renderer fast path against its original implementation (diagnostic)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace sa2::api {
// The native Direct3D layer's [api] report line (src/me/sa2_api_*.cpp, left out: it names SA2's Direct3D functions).
void Report() {}
}  // namespace sa2::api

// Codegen checks and instruction-form self-checks use their real implementations.

// DAO-NX (2026-12-28, phase 5): what Renut's now-live hooks reference from ME2's game code (app/me2_src, not built).
// Each keeps the behaviour Lazarus had with the feature off.
#include <atomic>
#include <cstdint>

// me2_hooks.cpp's cvar, read once by Renut's frame pacing (sa2_renut_pacing.cpp): off, the game's presentation interval
// caps its frame rate, as on the console.
REXCVAR_DEFINE_BOOL(me2_unlock_framerate, false, "ME2",
                    "Remove the guest presentation-interval frame cap; display VSync remains controlled by "
                    "renut_vsync. Read at startup")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// me2_frame_diag.cpp: UE3 had its rendering suspended (the Swap hook keeps the last picture then). DAO: never.
std::atomic<bool> g_me2_d3d_suspended{false};

// me_hot_guest.cpp: ME2's check of the draws' shader constants (0: off, so Me2BadConstsDraw is never called).
extern "C" int8_t g_me2_bad_consts = 0;
extern "C" void Me2BadConstsDraw(const uint8_t*, uint32_t) {}

// me2_write_census.cpp: the device write census (a diagnostic build's; a no-op otherwise, as here).
extern "C" void Me2CensusDeviceStart() {}
extern "C" void Me2CensusDeviceTick() {}
