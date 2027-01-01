#pragma once
#include <cstdlib>
#define REXLOG_INFO(...) (void)0
#define REXLOG_WARN(...) std::abort()  // the native code found itself wrong
