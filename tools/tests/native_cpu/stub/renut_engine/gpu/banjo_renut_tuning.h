// See ../../rex/ppc.h.
#pragma once
#include <cstddef>
#include <thread>
namespace banjo::renut_gpu {
inline void StartLongLivedThread(void (*fn)(), size_t) { new std::thread(fn); }
}  // namespace banjo::renut_gpu
