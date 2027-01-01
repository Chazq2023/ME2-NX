// app/me2nx_src/me2nx_native_cpu.cpp itself, with stand-ins for the SDK (stub/), as a library for native_test.py. The game
// functions it calls go to the interpreter there.
#include "../../../app/me2nx_src/me2nx_native_cpu.cpp"
REX_HOOK_RAW(sub_8253A830);  // app/me2nx_src/me2nx_native_bones.cpp, compiled beside this file
REX_HOOK_RAW(sub_82555668);
REX_HOOK_RAW(sub_82E40AD0);  // app/me2nx_src/me2nx_native_sound.cpp
REX_HOOK_RAW(sub_82E4A188);
REX_HOOK_RAW(sub_82E4A510);
REX_HOOK_RAW(sub_8254C078);  // app/me2nx_src/me2nx_native_shadows.cpp
REX_HOOK_RAW(sub_8255BDE8);
REX_HOOK_RAW(sub_8249B9D8);
#include "sa2_capture.h"
void me2nx::tree::Written(const uint8_t*, uint32_t, uint32_t, const char*) {}  // nothing is watched here
std::atomic<uint64_t> g_sa2_game_frames{0};
std::atomic<uint32_t> me2nx::memory::g_deleting{};

namespace {
using GameCode = void (*)(uint32_t address, PPCContext* ctx);
GameCode g_game = nullptr;

template <uint32_t kAddress>
void Fixed(PPCContext& ctx, uint8_t*) {
  g_game(kAddress, &ctx);
}
// A pointer for any address: one function an entry.
constexpr int kSlots = 128;
uint32_t g_slot[kSlots];
template <int I>
void Slot(PPCContext& ctx, uint8_t*) {
  g_game(g_slot[I], &ctx);
}
template <int... I>
PPCFunc* SlotFunction(int i, std::integer_sequence<int, I...>) {
  static PPCFunc* const functions[] = {Slot<I>...};
  return functions[i];
}
}  // namespace

PPCFunc* rex::runtime::ResolveIndirectFunction(uint32_t address) {
  for (int i = 0; i < kSlots; ++i) {
    if (g_slot[i] == 0) g_slot[i] = address;
    if (g_slot[i] == address) return SlotFunction(i, std::make_integer_sequence<int, kSlots>());
  }
  std::abort();
}

#define GAME(address) \
  extern "C" void __imp__sub_##address(PPCContext& ctx, uint8_t* base) { Fixed<0x##address##u>(ctx, base); }
GAME(827AFE00) GAME(827AF930) GAME(827A2680) GAME(8249B988) GAME(822B0F58) GAME(82C39310) GAME(823362B8) GAME(822C1E88)
GAME(8279C5E8) GAME(82D55AA0) GAME(8253A830) GAME(825399E0) GAME(82555668) GAME(825B2100) GAME(822C1CC0)
GAME(8254C078) GAME(8255BDE8) GAME(8249B9D8) GAME(82615420) GAME(82348BB0)
GAME(82E40AD0) GAME(82E4A188) GAME(82E4A510)
GAME(82E86220) GAME(82E85600) GAME(82E86A78) GAME(82E7FF00)  // the echo and the limiter: tools/tests/native_ref
GAME(82335DB0) GAME(825D9FD0) GAME(830463B0)  // threads and the physics, not called here
#undef GAME
#define GAME(address) \
  extern "C" void sub_##address(PPCContext& ctx, uint8_t* base) { Fixed<0x##address##u>(ctx, base); }
GAME(827CF6F0) GAME(827CF898) GAME(822C9338) GAME(82A7E880) GAME(82A7EB80)

extern "C" void set_game(GameCode f) { g_game = f; }
extern "C" int native(uint32_t address, uint8_t* base, PPCContext* ctx) {
  switch (address) {
    case 0x827AF930: sub_827AF930(*ctx, base); return 1;
    case 0x822C1E88: sub_822C1E88(*ctx, base); return 1;
    case 0x8279C5E8: sub_8279C5E8(*ctx, base); return 1;
    case 0x82D55AA0: sub_82D55AA0(*ctx, base); return 1;
    case 0x82D51500: sub_82D51500(*ctx, base); return 1;
    case 0x82D55A00: sub_82D55A00(*ctx, base); return 1;
    case 0x8253A830: sub_8253A830(*ctx, base); return 1;
    case 0x82555668: sub_82555668(*ctx, base); return 1;
    case 0x82E40AD0: sub_82E40AD0(*ctx, base); return 1;
    case 0x82E4A188: sub_82E4A188(*ctx, base); return 1;
    case 0x82E4A510: sub_82E4A510(*ctx, base); return 1;
    case 0x8254C078: sub_8254C078(*ctx, base); return 1;
    case 0x8255BDE8: sub_8255BDE8(*ctx, base); return 1;
    case 0x8249B9D8: sub_8249B9D8(*ctx, base); return 1;
  }
  return 0;
}
extern "C" void next_frame() { ++g_sa2_game_frames; }
extern "C" void forget_names() { g_names.Forget(); }
