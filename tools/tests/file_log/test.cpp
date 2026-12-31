// The log begun and ended while threads write to it (StartFileLog, StopFileLog in sdk/src/core/logging.cpp).
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>
#include <rex/logging.h>
namespace fs = std::filesystem;
static int bad = 0;
static void Is(bool ok, const char* what) { if (!ok) ++bad; std::printf("%s %s\n", ok ? "ok   " : "WRONG", what); }
static size_t Lines(const fs::path& p, const char* with) {
  std::ifstream in(p); size_t n = 0;
  for (std::string l; std::getline(in, l);) n += l.find(with) != std::string::npos;
  return n;
}
int main(int, char** argv) {
  const fs::path dir = fs::path(argv[1]) / "logs";
  rex::InitLoggingEarly();
  rex::LogConfig config;  // as a release: no file
  rex::InitLogging(config);
  std::string error;
  REXLOG_INFO("before");
  Is(!fs::exists(dir) && !rex::FileLogOn(), "no file and no folder while it is off");
  Is(rex::StartFileLog(dir.string(), "me1", error) && rex::FileLogOn(), "begins");
  REXLOG_INFO("first");
  Is(rex::StartFileLog(dir.string(), "me1", error), "beginning twice is one log");
  rex::StopFileLog();
  REXLOG_INFO("between");
  const auto one = dir / "me2nx_001.log";
  Is(Lines(one, "first") == 1 && Lines(one, "before") == 0 && Lines(one, "between") == 0, "only the lines meanwhile, written when it ends");
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) threads.emplace_back([&, t] { for (int i = 0; !stop; ++i) { REXLOG_INFO("thread {} line {}", t, i); if (i % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
  bool all = true;
  for (int i = 0; i < 40; ++i) {
    all &= rex::StartFileLog(dir.string(), "me1", error);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (i % 7 == 0) rex::FlushLogging();
    rex::StopFileLog();
  }
  stop = true; for (auto& t : threads) t.join();
  Is(all && fs::exists(dir / "me2nx_041.log"), "40 times on and off with four threads writing");
  bool whole = true; size_t lines = 0;
  for (const auto& e : fs::directory_iterator(dir)) { std::ifstream in(e.path()); for (std::string l; std::getline(in, l); ++lines) whole &= l.starts_with("[20"); }
  Is(whole && lines > 1000, "every line whole");
  std::ofstream(fs::path(argv[1]) / "file") << "x";
  Is(!rex::StartFileLog((fs::path(argv[1]) / "file" / "logs").string(), "me1", error) && !error.empty() && !rex::FileLogOn(), "a folder that cannot be made: refused, with the reason");
  std::printf("      (%s; %zu lines)\n", error.c_str(), lines);
  rex::ShutdownLogging();
  std::puts(bad ? "file log: WRONG" : "file log: ok"); return bad != 0;
}
