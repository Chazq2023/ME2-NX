// ME1-NX (2026-12-31): the characters' skeletons: fewer poses for those nobody sees (me2nx_pose_rate.h), and their memory
// asked for ahead.
//
// USkeletalMeshComponent::Tick (sub_824C1058) was a quarter of the game thread's work in a fight (run 19's stacks) and 8 ms
// a frame on the Citadel (run 24), most of it UpdateSkelPose (sub_824C5B50) and the transform update after it. The
// animations' own tick is before that and goes on as ever: their time, their notifies (steps, sounds), what they lead to.
//
// A character that is drawn takes a new pose in every frame, however small it is. (For one run those a tenth of the picture
// high took every second one. In a cutscene the picture is not taken by the camera the mesh's tick asks for its distance, so
// the people right in front of it went at half the rate: run 25, the way into the Citadel. No rule may lean on that camera
// alone.) Less often is only for an actor that
//   - is a character or a placed object (me2nx::MayWait): a cutscene's cameras hang on skeletons that are never seen. A
//     conversation's stage may wait too, but only farther than kStage from the picture and the game's camera; and
//   - was not rendered for a second, and
//   - is not within kClose of where the picture is taken from (SeenFrom: the rendering thread's own view, right in a
//     cutscene too) nor of the point the camera looks at: the next shot of a conversation is of it, and
//   - has no skeleton that moves it (root motion) or has physics blended in (it falls).
// Every fourth frame then (me2nx_unseen_pose_every), every second one within kShadow of an actor that is in the picture: its
// shadow may be too. Before run 26 everyone within 15 m of anyone in the picture took every pose, which on the Presidium
// was nearly everyone: of 88 skeletons out of sight 21 went without one.
//
// The engine leaves the pose out by itself for a mesh not rendered for a second, unless bUpdateSkelWhenNotRendered is set,
// and here it is set for all: the flag is taken away for the length of the tick.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_logging.h"
#include "me2nx_pose_rate.h"
#include "me2nx_skeletons.h"
#include "me2nx_tick.h"

REXCVAR_DEFINE_INT32(me2nx_unseen_pose_every, 4, "ME2/CPU",
                     "A character out of sight and not close to the camera takes a new pose every so many frames (every "
                     "second one near someone in sight); 1 = every frame, as the game does")
    .range(1, 8)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern std::atomic<uint64_t> g_sa2_game_frames;  // src/sa2_capture.cpp: counted at each Swap

REX_EXTERN(__imp__sub_824C1058);  // USkeletalMeshComponent::Tick(FLOAT seconds)
REX_EXTERN(__imp__sub_824C5B50);  // USkeletalMeshComponent::UpdateSkelPose(FLOAT seconds, UBOOL face)
REX_EXTERN(__imp__sub_827BF918);  // the point a camera looks at: FVector(camera)

namespace {

// USkeletalMeshComponent (Engine.xxx has the order of the properties, sub_824C5B50 the offsets).
constexpr uint32_t kOwner = 76;
constexpr uint32_t kLastRender = 608;
constexpr uint32_t kSkeletalMesh = 640, kAnimations = 648, kNodes = 652, kMeshObject = 676, kSpaceBases = 684,
                   kLocalAtoms = 696, kRequired = 708, kParent = 720;
constexpr uint32_t kPhysicsWeight = 672;
constexpr uint32_t kFlags = 868;
constexpr uint32_t kUpdateWhenNotRendered = 0x80000000u;
constexpr uint32_t kRootMotion = 1008;             // RootMotionMode, PreviousRMM, PendingRMM, OldPendingRMM: a byte each
constexpr uint8_t kIgnore = 2;                     // RMM_Ignore
constexpr uint32_t kRootRotation = 1016;           // RootMotionRotationMode, a byte; 0: RMRM_Ignore
constexpr uint32_t kComponentSize = 1152;
// AActor
constexpr uint32_t kActorLastRender = 188, kActorLocation = 260;
// ACamera: the view it has, FTPOV: a location, a rotation, the angle across
constexpr uint32_t kView = 524, kViewAngle = 548;

constexpr uint32_t kWorld = 0x82EAEA94u;    // GWorld; + 84 its persistent level, + 60 its actors, the first: AWorldInfo
constexpr uint32_t kTimeSeconds = 740;      // AWorldInfo::TimeSeconds
constexpr float kUnseen = 1.0f;             // seconds, as the engine's own rule
constexpr float kClose = 1000.0f;           // 10 m
constexpr float kShadow = 800.0f;           // 8 m
constexpr float kStage = 8000.0f;           // 80 m: a stage's own cameras are 34 m from it at most, and animations move them

uint32_t Load(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
}
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }

struct Point {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
Point LoadPoint(const uint8_t* base, uint32_t va) { return {LoadF(base, va), LoadF(base, va + 4), LoadF(base, va + 8)}; }
bool Within(float distance, const Point& a, const Point& b) {
  const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
  return x * x + y * y + z * z < distance * distance;
}

// Where the last pictures were taken from: UE3's rendering thread writes, the game's reads. More than one for a frame with
// more than one view. A point half written is one of two right ones mixed, for a frame.
struct Eye {
  std::atomic<float> x{0.0f}, y{0.0f}, z{0.0f};
  std::atomic<uint64_t> frame{0};  // 0: none yet
};
constexpr uint32_t kEyes = 4;
constexpr uint64_t kFresh = 4;  // frames: the rendering thread is up to two behind
Eye g_eyes[kEyes];

// The skeletons tick in the same order every frame, and most of what a tick reads was last read a frame ago: it waits for
// the memory line after line (29 % of the tick's own samples were on its first look at the mesh). So while one ticks, the
// lines the next one read in the frame before are asked for. Only asked for: an address that is no longer one is harmless.
class Ahead {
  static constexpr uint32_t kNodesAhead = 12;

 public:
  void Begin(const uint8_t* base, uint32_t component) {
    if (Entry& last = Of(last_); last.component == last_) last.next = component;
    last_ = component;
    Entry& e = Of(component);
    if (e.component != component) e.component = component, e.next = 0, e.count = 0;
    if (!e.next) return;
    for (uint32_t i = 0; i < kComponentSize; i += 64) Fetch(base + e.next + i);
    const Entry& n = Of(e.next);
    if (n.component != e.next) return;
    for (uint32_t i = 0; i < n.count; ++i) Fetch(base + n.lines[i]);
  }

  // What the tick of `component` read, for the next frame.
  void End(const uint8_t* base, uint32_t component) {
    Entry& e = Of(component);
    if (e.component != component) return;
    e.count = 0;
    const auto add = [&](uint32_t field, std::initializer_list<uint32_t> offsets) {
      if (const uint32_t p = Load(base, component + field))
        for (const uint32_t o : offsets) e.lines[e.count++] = p + o;
    };
    add(kSkeletalMesh, {0, 64, 128, 256});
    add(kMeshObject, {0, 64});
    add(kOwner, {0, 64, 128, 256, 320});
    add(kAnimations, {0, 128, 192});
    add(kSpaceBases, {0, 64, 128, 192});
    add(kLocalAtoms, {0, 64});
    add(kRequired, {0});
    add(kParent, {640, 704});
    add(kNodes, {0});
    if (const uint32_t list = Load(base, component + kNodes))
      for (uint32_t i = 0, n = std::min(Load(base, component + kNodes + 4), kNodesAhead); i < n; ++i) {
        const uint32_t node = Load(base, list + 4 * i);
        for (const uint32_t o : {0u, 128u, 192u}) e.lines[e.count++] = node + o;  // + 192: a sequence's time and rate
      }
  }

 private:
  struct Entry {
    uint32_t component = 0, next = 0, count = 0;
    uint32_t lines[24 + 3 * kNodesAhead];
  };
  static void Fetch(const uint8_t* p) { __builtin_prefetch(p, 0, 2); }  // into the second level: it is a lot at once
  Entry& Of(uint32_t component) { return entries_[((component >> 4) * 0x9E3779B1u) >> 23]; }

  uint32_t last_ = 0;
  std::array<Entry, 512> entries_{};
};

struct GameMemory {
  const uint8_t* base;
  uint32_t u32(uint32_t va) const { return Load(base, va); }
  uint16_t u16(uint32_t va) const { return __builtin_bswap16(*reinterpret_cast<const uint16_t*>(base + va)); }
};

struct Skeletons {
  me2nx::PoseRate rate;
  me2nx::MayWait<GameMemory> may_wait;
  Ahead ahead;
  const uint32_t unseen_every = uint32_t(REXCVAR_GET(me2nx_unseen_pose_every));
  uint32_t tick = 0;            // me2nx::tick's, the last seen here
  uint32_t looking = 0;         // the mesh whose tick this is: the point sub_827BF918 gives is the camera's
  bool known = false;
  Point focus;                  // the point the camera looks at
  std::vector<Point> seen, seen_now;  // where the actors rendered in the last second were in the last tick; so far in this
  // For the log, since the last line.
  uint32_t ticks = 0, frames = 0, unseen = 0, rigs = 0, stages = 0, close = 0, tied = 0, waited = 0;
  double ms = 0.0;
  Point eye;                    // the game's camera, and the angle across its picture in degrees
  float angle = 0.0f;
};

// The game's thread's: its first tick makes it.
Skeletons& Get() {
  static Skeletons s;
  return s;
}

// How often an actor's skeletons take a pose (above). Asked once a tick.
uint32_t Every(Skeletons& s, const uint8_t* base, me2nx::PoseRate::Actor& a) {
  a.unseen = false;
  const uint32_t world = Load(base, kWorld);
  const uint32_t level = world ? Load(base, world + 84) : 0;
  const uint32_t actors = level ? Load(base, level + 60) : 0;
  const uint32_t info = actors ? Load(base, actors) : 0;
  if (!info) return 1;
  const Point at = LoadPoint(base, a.actor + kActorLocation);
  if (!(LoadF(base, a.actor + kActorLastRender) < LoadF(base, info + kTimeSeconds) - kUnseen)) {
    s.seen_now.push_back(at);
    return 1;
  }
  a.unseen = true;
  const me2nx::Waits kind = s.may_wait(GameMemory{base}, a.actor);
  if (kind == me2nx::Waits::kNever) {
    ++s.rigs;
    return 1;
  }
  const bool stage = kind == me2nx::Waits::kStage;
  const float reach = stage ? kStage : kClose;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  bool known = false, close = s.known && (Within(reach, at, s.focus) || (stage && Within(reach, at, s.eye)));
  for (const Eye& e : g_eyes) {
    const uint64_t of = e.frame.load(std::memory_order_acquire);
    if (!of || of + kFresh < frame) continue;
    known = true;
    close |= Within(reach, at, {e.x.load(std::memory_order_relaxed), e.y.load(std::memory_order_relaxed),
                                 e.z.load(std::memory_order_relaxed)});
  }
  if (!known || close) {
    ++s.close;
    return 1;
  }
  if (stage) {
    ++s.stages;
    return s.unseen_every;
  }
  for (const Point& p : s.seen)
    if (Within(kShadow, at, p)) return std::min(s.unseen_every, 2u);
  return s.unseen_every;
}

}  // namespace

namespace me2nx::skeletons {
void SeenFrom(float x, float y, float z, uint64_t frame) {
  static uint32_t next = 0;  // the rendering thread's alone
  Eye& e = g_eyes[next++ % kEyes];
  e.x.store(x, std::memory_order_relaxed);
  e.y.store(y, std::memory_order_relaxed);
  e.z.store(z, std::memory_order_relaxed);
  e.frame.store(std::max<uint64_t>(frame, 1), std::memory_order_release);
}

std::string Report() {
  Skeletons& s = Get();
  if (!s.frames) return {};
  const double n = s.frames;
  const Eye* newest = &g_eyes[0];
  for (const Eye& e : g_eyes)
    if (e.frame.load() > newest->frame.load()) newest = &e;
  std::string line = fmt::format("a frame: {:.1f} skeletons, {:.2f} ms; {:.1f} not seen for a second ({:.1f} actors of them "
                                 "close to the camera, {:.1f} that may carry a camera, {:.1f} stages far away), {:.1f} moved by their animation or physics; {:.1f} kept their pose; "
                                 "the picture from {:.0f} {:.0f} {:.0f}, the game's camera at {:.0f} {:.0f} {:.0f}, {:.0f} degrees",
                                 s.ticks / n, s.ms / n, s.unseen / n, s.close / n, s.rigs / n, s.stages / n, s.tied / n, s.waited / n, newest->x.load(),
                                 newest->y.load(), newest->z.load(), s.eye.x, s.eye.y, s.eye.z, s.angle);
  s.ticks = s.frames = s.unseen = s.rigs = s.stages = s.close = s.tied = s.waited = 0;
  s.ms = 0.0;
  return line;
}
}  // namespace me2nx::skeletons

// void USkeletalMeshComponent::Tick(FLOAT seconds) [sub_824C1058]
REX_HOOK_RAW(sub_824C1058) {
  if (!me2nx::tick::Inside(&ctx)) {
    __imp__sub_824C1058(ctx, base);
    return;
  }
  Skeletons& s = Get();
  if (const uint32_t tick = me2nx::tick::g_state.ticks; tick != s.tick) {
    s.tick = tick;
    s.rate.NextTick();
    s.seen.swap(s.seen_now);
    s.seen_now.clear();
    ++s.frames;
  }
  ++s.ticks;
  const bool measure = me2nx::logging::On();
  const auto from = measure ? me2nx::tick::Clock::now() : me2nx::tick::Clock::time_point{};
  const uint32_t component = ctx.r3.u32;
  s.ahead.Begin(base, component);

  bool hide = false;  // take its bUpdateSkelWhenNotRendered away
  const uint32_t owner = Load(base, component + kOwner);
  me2nx::PoseRate::Actor* const actor =
      owner ? s.rate.Of(owner, [&](me2nx::PoseRate::Actor& a) { return Every(s, base, a); }) : nullptr;
  if (actor) {
    const uint8_t* const root = base + component + kRootMotion;
    const bool tied = root[0] != kIgnore || root[1] != kIgnore || root[2] != root[3] || base[component + kRootRotation] != 0 ||
                      LoadF(base, component + kPhysicsWeight) != 0.0f;
    actor->tied_now |= tied;
    s.tied += tied, s.unseen += actor->unseen;
    if (!tied && s.rate.Waits(*actor) && (Load(base, component + kFlags) & kUpdateWhenNotRendered)) {
      const uint32_t info = Load(base, Load(base, Load(base, Load(base, kWorld) + 84) + 60));
      hide = LoadF(base, component + kLastRender) < LoadF(base, info + kTimeSeconds) - kUnseen &&
             s.rate.Owe(component, float(ctx.f1.f64));
      s.waited += hide;
    }
  }
  if (hide) Store(base, component + kFlags, Load(base, component + kFlags) & ~kUpdateWhenNotRendered);
  s.looking = component;
  __imp__sub_824C1058(ctx, base);
  s.looking = 0;
  if (hide) Store(base, component + kFlags, Load(base, component + kFlags) | kUpdateWhenNotRendered);
  s.ahead.End(base, component);
  if (measure) s.ms += std::chrono::duration<double, std::milli>(me2nx::tick::Clock::now() - from).count();
}

// void USkeletalMeshComponent::UpdateSkelPose(FLOAT seconds, UBOOL face) [sub_824C5B50]
REX_HOOK_RAW(sub_824C5B50) {
  // The poses it went without are made up for: its face and sounds go by the time given here.
  if (ctx.f1.f64 > 0.0 && me2nx::tick::Inside(&ctx)) ctx.f1.f64 = double(float(ctx.f1.f64) + Get().rate.Behind(ctx.r3.u32));
  __imp__sub_824C5B50(ctx, base);
}

// FVector ACamera::...() const [sub_827BF918]: result in r3's memory. The mesh's tick asks it for its distance.
REX_HOOK_RAW(sub_827BF918) {
  const uint32_t result = ctx.r3.u32, camera = ctx.r4.u32;
  __imp__sub_827BF918(ctx, base);
  if (!me2nx::tick::Inside(&ctx)) return;
  Skeletons& s = Get();
  if (!s.looking) return;
  s.focus = LoadPoint(base, result);
  s.eye = LoadPoint(base, camera + kView);
  s.angle = LoadF(base, camera + kViewAngle);
  s.known = true;
}
