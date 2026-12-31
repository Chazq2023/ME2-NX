// app/me2nx_src/me2nx_native_cpu.cpp itself, with stand-ins for the SDK (stub/), as a library for native_test.py. The game
// functions it calls go to the interpreter there.
#include "../../../app/me2nx_src/me2nx_native_cpu.cpp"
REX_HOOK_RAW(sub_824C2318);  // app/me2nx_src/me2nx_native_bones.cpp, compiled beside this file
REX_HOOK_RAW(sub_826545D0);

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
GAME(82B5FE38) GAME(82B5F1C0) GAME(82B5F288) GAME(82B5F8D8) GAME(82B60B18) GAME(82302CF0) GAME(823029B8) GAME(82210A50)
GAME(824C2318) GAME(826545D0) GAME(824E5AB8) GAME(82262ED8) GAME(82210368) GAME(82210298)
GAME(82303830) GAME(82248CC0) GAME(8230B728) GAME(822FE7B0) GAME(82210970) GAME(8244BD40) GAME(82389648) GAME(82AC4AF0)

extern "C" void set_game(GameCode f) { g_game = f; }
extern "C" void set_helpers(int n) { me2nx_native_gc_helpers = n; }
extern "C" int native(uint32_t address, uint8_t* base, PPCContext* ctx) {
  switch (address) {
    case 0x82B5FE38: sub_82B5FE38(*ctx, base); return 1;
    case 0x82302CF0: sub_82302CF0(*ctx, base); return 1;
    case 0x823029B8: sub_823029B8(*ctx, base); return 1;
    case 0x82210970: sub_82210970(*ctx, base); return 1;
    case 0x82389648: sub_82389648(*ctx, base); return 1;
    case 0x82AC4AF0: sub_82AC4AF0(*ctx, base); return 1;
    case 0x82AC5400: sub_82AC5400(*ctx, base); return 1;
    case 0x824C2318: sub_824C2318(*ctx, base); return 1;
    case 0x826545D0: sub_826545D0(*ctx, base); return 1;
    case 0x82AC4A50: sub_82AC4A50(*ctx, base); return 1;
    case 0x8244BD40:  // only inside a tick of the game's thread
      me2nx::tick::g_state.thread = ctx;
      sub_8244BD40(*ctx, base);
      me2nx::tick::g_state.thread = nullptr;
      return 1;
  }
  return 0;
}
extern "C" void forget_names() { g_names.Forget(); }
extern "C" void forget_properties() { g_properties.Forget(); }
extern "C" int gc_threads() { return g_gc.Threads(); }

// The packer that remembers which sizes did not fit against one that never placed anything before, at every step, on
// `cases` textures. The number of the first case that differs, or -1. (native_test.py compares single steps with the
// game's code; the sizes that only fit again at one of the new corners are too rare for its interpreter.)
#include <random>
extern "C" int packer_memory(int first, int cases, int* no_room) {
  constexpr uint32_t kPacker = 0x100, kRects = 0x200, kAnchors = 0x1000, kSize = 0x2000;  // 150 steps fit
  struct Host {
    uint8_t* base;
    void GrowRects(uint32_t n) { Store(base, kPacker + 24, n), Store(base, kPacker + 28, n + 16); }
    void GrowAnchors(uint32_t n) { Store(base, kPacker + 40, n), Store(base, kPacker + 44, n + 16); }
    void DropLastAnchor() { Store(base, kPacker + 40, 0); }
  };
  for (int c = first; c < first + cases; ++c) {
    std::mt19937 r(c);
    const auto upto = [&](int n) { return 1 + int(r() % uint32_t(n)); };
    const int width = 40 + r() % 100, height = 40 + r() % 100;
    std::vector<uint8_t> one(kSize), two;
    Store(one.data(), kPacker + 20, kRects), Store(one.data(), kPacker + 36, kAnchors), Store(one.data(), kPacker + 40, 1);
    int sizes[12][2];
    for (int i = 0; i < 12; ++i) {
      sizes[i][0] = upto(i < 3 ? width : i < 6 ? 12 : 30);
      sizes[i][1] = upto(i < 3 ? 12 : i < 6 ? height : 30);
    }
    me2nx::Packer old;
    for (int step = 0; step < 150; ++step) {
      const int* size = sizes[r() % 12];
      two = one;
      me2nx::Packer fresh;
      int32_t x = 0, y = 0, fresh_x = 0, fresh_y = 0;
      const bool placed = old.Place(one.data(), kPacker, width, height, size[0], size[1], Host{one.data()}, x, y);
      const bool wanted =
          fresh.Place(two.data(), kPacker, width, height, size[0], size[1], Host{two.data()}, fresh_x, fresh_y);
      if (placed != wanted || x != fresh_x || y != fresh_y || one != two) return c;
      *no_room += !placed;
    }
  }
  return -1;
}
