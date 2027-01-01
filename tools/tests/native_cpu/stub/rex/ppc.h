// Stand-ins for the SDK's headers: just what app/me2nx_src/me2nx_native_cpu.cpp uses.
#pragma once
#include <cstdint>
union PPCRegister {
  uint64_t u64;
  int64_t s64;
  uint32_t u32;
  int32_t s32;
  double f64;
};
struct PPCContext {
  PPCRegister r1, r3, r4, r5, r6, r7, r8, r9, r10, f1, f2, f3, f4, f5, f6;
};
using PPCFunc = void(PPCContext& ctx, uint8_t* base);
namespace rex::runtime {
PPCFunc* ResolveIndirectFunction(uint32_t address);
}
#define REX_EXTERN(name) extern "C" void name(PPCContext& ctx, uint8_t* base)
#define REX_HOOK_RAW(name) extern "C" void name(PPCContext& ctx, uint8_t* base)
