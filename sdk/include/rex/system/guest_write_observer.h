// ME2-NX (2027-01-01): what is told where the SDK itself writes into the game's memory (a file's bytes), for the search for
// what overwrites something of the game's (the app's me2nx_collision_tree.cpp). nullptr: nobody asks.
#pragma once

#include <atomic>
#include <cstdint>

namespace rex::system {
using GuestWriteObserver = void (*)(uint32_t guest_address, uint32_t bytes, const char* how);
inline std::atomic<GuestWriteObserver> g_guest_write_observer{nullptr};
}  // namespace rex::system
