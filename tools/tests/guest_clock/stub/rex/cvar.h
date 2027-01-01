#pragma once
#include <cstdint>
namespace rex::cvar { enum class Lifecycle { kInitOnly }; struct D { int lifecycle(Lifecycle) { return 0; } }; }
#define REXCVAR_DEFINE_BOOL(n, d, g, t) bool FLAGS_##n = d; [[maybe_unused]] static rex::cvar::D reg_##n = rex::cvar::D()
#define REXCVAR_DEFINE_INT32(n, d, g, t) int32_t FLAGS_##n = d; [[maybe_unused]] static auto reg_##n = rex::cvar::D()
#define REXCVAR_GET(n) FLAGS_##n
#define REXCVAR_DECLARE(t, n) extern t FLAGS_##n
