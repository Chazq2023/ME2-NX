// Stand-ins for the parts of the SDK the logging names.
#include <optional>
#include <string>
#include <string_view>
#include <rex/platform/env.h>
#include <rex/sys_counters.h>
#include <rex/thread.h>
namespace rex {
namespace thread { void set_current_thread_name(std::string_view) {} }
namespace platform::env { decltype(get(std::string_view{})) get(std::string_view) { return {}; } }
namespace syscount { void Census(unsigned, unsigned long long) {} }
}  // namespace rex
