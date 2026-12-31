// The frame kept in hand (app/me2nx_src/me2nx_frame_queue.h) against a model of the game's three threads, the GPU and the
// display: c++ -std=c++20 -O2 -I app/me2nx_src test.cpp. Work times as run 23's log has them for the Citadel.
#include <cmath>
#include <cstdio>
#include <deque>
#include <random>
#include <vector>

#include "me2nx_frame_queue.h"

namespace {

constexpr double kPeriod = 1000.0 / 60.0;

struct Load {
  const char* name;
  double game, spread, render, gpu, gpu_spread;
  double gc_every, gc;      // seconds, ms
  double burst_every, burst_frames, burst;  // seconds, frames, ms more in each
};

struct Result {
  double on_time = 0, late = 0, fps = 0, latency = 0;
  double over34 = 0;  // of 300 frames, as the log's [frames] lines count them: from Swap to Swap, without the pacing
  uint32_t corrected = 0, longest = 0;
};

uint64_t Ns(double ms) { return uint64_t(ms * 1e6); }

// Frame by frame: the game's thread (one frame ahead of its rendering thread at most), that thread up to its Swap, the
// pacing there, the GPU, the display's queue.
Result Run(const Load& l, bool queue, double seconds, uint32_t seed, double compositor_error = 0.0,
           uint32_t lead = me2nx::FrameQueue::kLeadHalves) {
  std::mt19937 rng(seed);
  std::normal_distribution<double> normal;
  std::uniform_real_distribution<double> uniform;
  me2nx::FrameQueue q;
  q.SetLead(lead);
  const uint32_t frames = uint32_t(seconds * 30);
  std::vector<double> done(1, 0.0), shown(1, 0.0), swap(1, 0.0), start(1, 0.0);  // by image, from 1
  double game_end = 5, render_end = 5, gpu_end = 5, refresh = kPeriod, due = 0, on_screen_at = 0, slow = 0, over = 0;
  uint32_t on_screen = 0, burst_left = 0;
  Result r;
  // The display up to time t: at a refresh the next finished image, if the one there has had its time.
  const auto display = [&](double t) {
    while (refresh <= t) {
      q.Refresh(Ns(refresh), Ns(kPeriod), [&](uint64_t i) { return i < done.size() && done[i] <= refresh; });
      const uint32_t interval = queue ? 2 : 1;
      if (on_screen + 1 < done.size() && done[on_screen + 1] + compositor_error <= refresh &&
          (!on_screen || refresh - on_screen_at > (interval - 0.5) * kPeriod)) {
        ++on_screen;
        shown.push_back(refresh);
        on_screen_at = refresh;
      }
      refresh += kPeriod;
    }
  };
  for (uint32_t k = 1; k <= frames; ++k) {
    if (uniform(rng) < 1.0 / (l.burst_every * 30)) burst_left = uint32_t(l.burst_frames);
    slow = 0.8 * slow + 0.6 * normal(rng);  // a heavy frame is seldom alone
    double game = std::max(12.0, l.game + l.spread * slow);
    if (uniform(rng) < 1.0 / (l.gc_every * 30)) game += l.gc;
    if (burst_left) --burst_left, game += l.burst;
    const double gpu = std::max(10.0, l.gpu + l.gpu_spread * normal(rng));
    start.push_back(game_end);
    game_end = std::max(game_end, k >= 3 ? swap[k - 2] : 0.0) + game;       // waits for the frame before the last
    render_end = std::max(render_end, game_end - game * 0.35) + l.render;  // the rendering thread follows the game's
    render_end = std::max(render_end, game_end);
    double t = render_end;
    display(t);
    // The Swap waits for its time, then hands the frame's last commands and its image to the renderer. (The other way round
    // comes to the same: an image is late when nothing is left in hand, and then nobody waits.)
    double release;
    q.Swapped();
    if (queue) {
      const uint64_t at = q.Release(Ns(t));
      release = at ? double(at) / 1e6 : std::max(t, due);
    } else {
      release = t <= due ? due : t;
      due = t <= due ? due + 1000.0 / 30 : t - due < 1000.0 / 60 ? due + 1000.0 / 30 : t + 1000.0 / 30;
    }
    // An image to draw into: free once the image three before this one has left the screen.
    double free_at = release;
    display(release);
    if (k > 3) while (on_screen < k - 2) { display(refresh); free_at = refresh - kPeriod; }
    over += t - swap[k - 1] > 34.0;
    const bool blocked = free_at > release + 0.5;
    const double present = std::max(release, free_at) + 1.4;
    gpu_end = std::max(gpu_end, present - 3.0) + gpu;
    done.push_back(gpu_end);
    q.Queued(k, blocked);
    q.FrameEnded();
    swap.push_back(release);
    render_end = release;
  }
  display(gpu_end + 200);
  uint32_t n = 0, ok = 0;
  double latency = 0;
  for (uint32_t i = 100; i + 1 < shown.size(); ++i) {
    const int held = int(std::lround((shown[i + 1] - shown[i]) / kPeriod));
    ++n;
    ok += held == 2;
    r.longest = std::max<uint32_t>(r.longest, held);
    latency += shown[i] - start[i];
  }
  r.on_time = 100.0 * ok / n;
  r.late = 100.0 - r.on_time;
  r.fps = 1000.0 * n / (shown[shown.size() - 1] - shown[100]);
  r.latency = latency / n;
  r.over34 = 300.0 * over / frames;
  r.corrected = q.Take().corrected;
  return r;
}

int bad = 0;
void Must(bool ok, const char* what) {
  if (!ok) ++bad, std::printf("WRONG: %s\n", what);
}

}  // namespace

int main() {
  const Load loads[] = {
      {"Eden Prime", 23.0, 3.0, 20, 24, 1.5, 30, 15, 60, 6, 8},
      {"Citadel", 28.5, 4.5, 24, 27, 1.5, 6, 15, 10, 6, 9},
      {"Citadel, the busiest 10 s", 29.5, 6.0, 25, 28, 2.0, 4, 16, 6, 8, 10},
      {"too much for 30 fps", 36.0, 3.0, 26, 28, 1.5, 6, 15, 12, 6, 8},
  };
  std::printf("%-28s %-10s %8s %8s %7s %9s %8s %6s %7s\n", "", "", "2 refr.", "not", "fps", "to screen", "longest", "fixed",
              ">34 ms");
  for (const Load& l : loads) {
    Result r[2];
    for (int queue = 0; queue < 2; ++queue) {
      r[queue] = Run(l, queue, 600, 7);
      std::printf("%-28s %-10s %7.1f%% %7.1f%% %7.2f %6.1f ms %8u %6u %7.0f\n", queue ? "" : l.name, queue ? "in hand" : "before",
                  r[queue].on_time, r[queue].late, r[queue].fps, r[queue].latency, r[queue].longest, r[queue].corrected, r[queue].over34);
    }
    Must(r[1].late <= r[0].late, "not smoother than before");
    Must(r[1].fps >= r[0].fps - 0.3, "slower than before");
    Must(r[1].latency < r[0].latency + 40, "much later on the screen");
  }
  // The display takes an image a little later than the count believes: the count must find its way back.
  const Result off = Run(loads[1], true, 600, 7, 1.5);
  std::printf("%-28s %-10s %7.1f%% %7.1f%% %7.2f %6.1f ms %8u %6u\n", "Citadel, display 1.5 ms late", "in hand", off.on_time,
              off.late, off.fps, off.latency, off.longest, off.corrected);
  Must(off.fps > 29.5, "loses its way when the display decides otherwise");

  // How much to keep in hand.
  for (uint32_t halves = 4; halves <= 7; ++halves) {
    const Result a = Run(loads[1], true, 600, 7, 0.0, halves), b = Run(loads[2], true, 600, 7, 0.0, halves);
    std::printf("lead %u half refreshes: Citadel %.1f%% late, %.1f ms; busiest %.1f%% late, %.1f ms\n", halves, a.late,
                a.latency, b.late, b.latency);
  }

  // By hand: nothing shown yet, a screen that went to sleep, frames without an image, a count that fell behind.
  me2nx::FrameQueue q;
  const auto yes = [](uint64_t) { return true; };
  const auto no = [](uint64_t) { return false; };
  const uint64_t p = 16'666'667;
  Must(q.Release(p) == 0, "releases by a screen it has not seen");
  q.Refresh(2 * p, p, yes);
  q.Swapped(), q.Queued(1, false), q.FrameEnded();
  q.Refresh(3 * p, p, yes);
  Must(q.OnScreen().first == 1, "the first image");
  q.Swapped();
  Must(q.Release(3 * p + 5) == 3 * p + 5, "the reserve is not filled at the start");
  q.FrameEnded();  // a frame that showed nothing
  q.Swapped();
  Must(q.Release(3 * p + 9) == 3 * p + 9, "a frame without an image has a place");
  Must(q.Release(10 * p + 200'000'000) == 0, "waits for a sleeping screen");
  q.FrameEnded(), q.FrameEnded(), q.FrameEnded();  // more than there were
  q.Swapped();
  Must(q.Release(3 * p + 10) == 3 * p + 10, "ended frames count twice");
  for (uint64_t i = 0; i < 6; ++i) q.Refresh((30 + i) * p, p, no), q.Queued(2 + i, false);
  Must(q.OnScreen().first == 5, "three images hold more than three");
  q.Queued(8, true);
  Must(q.OnScreen().first == 6 && q.OnScreen().second == 35 * p, "a full queue does not set the count right");
  for (int i = 0; i < 50; ++i) {
    const uint64_t now = 40 * p + i;
    q.Refresh(40 * p, p, no);
    q.Swapped();
    Must(q.Release(now) <= now + 3 * p, "a wrong count holds the game");
  }
  std::puts(bad ? "frame queue: WRONG" : "frame queue: ok");
  return bad != 0;
}
