// See ppc.h.
#pragma once
namespace rex::cvar {
enum class Lifecycle { kInitOnly };
struct Defined {
  Defined range(int, int) const { return {}; }
  Defined lifecycle(Lifecycle) const { return {}; }
};
}  // namespace rex::cvar
#define REXCVAR_DEFINE_BOOL(name, value, ...) \
  bool name = value;                          \
  [[maybe_unused]] static const rex::cvar::Defined name##_defined = rex::cvar::Defined()
#define REXCVAR_DEFINE_INT32(name, value, ...) \
  int name = value;                            \
  [[maybe_unused]] static const rex::cvar::Defined name##_defined = rex::cvar::Defined()
#define REXCVAR_GET(name) name
