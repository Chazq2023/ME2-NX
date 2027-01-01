// ME2-NX (2027-01-01): a lamp draws only what it lights.
//
// After the scene in colour, Unreal draws each lamp's light on top: every object the lamp can reach once more, for each lamp.
// In a wide fight that is a third to a half of some 3,000 draws a frame, and the thread that draws is the limit there (runs 11
// and 14). Whether a lamp reaches an object is decided when one of them appears, ball against ball [sub_82688BF8]: the ball
// around a wall or a floor is huge, and a spot light shines only one way. So many of these draws light nothing.
//
// Here the object's box is tested against what the lamp really lights, and only where the player sees it
// (me2nx_light_reach.h). The picture is the same: the pass adds light, its shaders discard what is beyond the lamp's radius,
// and outside the cone they multiply by 0.
//
// sub_826896E0(renderer, lamp, group) draws one lamp for each view: first the fixed meshes, by material [the lamp's function 0
// of its group's lists: sub_82346620 and sub_823266B8 for lamps with a place, directional and sky light have others], of
// those whose bit is set in the view's map; then two lists of moving objects. The bits of what is not lit are taken out of the
// map for the call, and so are those objects of the lists.
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "me2nx_light_reach.h"
#include "me2nx_passes.h"  // the next meshes' memory ahead
#include "sa2_capture.h"  // g_sa2_game_frames: counted at each Swap

REXCVAR_DEFINE_BOOL(me2nx_light_reach, true, "ME2/CPU",
                    "A lamp draws only the objects it really lights where the player sees them; off = all its rough test lets "
                    "through, as in the game");

REX_EXTERN(__imp__sub_826896E0);
REX_EXTERN(__imp__sub_82346620);
REX_EXTERN(__imp__sub_823266B8);

namespace {
using namespace me2nx::light;

uint32_t Load(const uint8_t* base, uint32_t va) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va)); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }

// FLightSceneInfo: +72, +88, +104 the way a spot light shines; +176 its place; +544 its radius; +932 and +940 the outer angle's
// cosine and sine. Its function 4 is the rough test, by which a point light and a spot light are told apart.
constexpr uint32_t kPointReaches = 0x82346480u, kSpotReaches = 0x82343048u;

// Of the thread that draws, during one lamp.
struct Now {
  uint32_t lamp = 0, view = 0;  // view: whose 'reach' it is
  Lamp shape;
  Reach reach, everywhere;      // what is lit and in view; what is lit
  // The last objects asked about: several meshes of one are often on different lists.
  static constexpr uint32_t kKept = 64;
  uint32_t object[kKept];
  bool lit[kKept];
  uint32_t lamps = 0, drawn = 0, dark = 0, unseen = 0;  // for the log
};
thread_local Now t_now;

struct Change {
  uint32_t at, value;
};
thread_local std::vector<Change> t_map, t_lists;  // what to put back

// A fixed mesh the lamp may draw.
struct Found {
  uint32_t entry, link, mesh, object;
};
thread_local std::vector<Found> t_found;

bool Shape(const uint8_t* base, uint32_t lamp, Lamp& shape) {
  const uint32_t test = Load(base, Load(base, lamp) + 16);
  if (test != kPointReaches && test != kSpotReaches) return false;
  for (uint32_t i = 0; i < 3; ++i) shape.at[i] = LoadF(base, lamp + 176 + 4 * i);
  shape.radius = LoadF(base, lamp + 544);
  shape.cone = false;
  if (!(shape.radius > 0.0f) || !(shape.radius < 1e6f)) return false;
  if (test == kSpotReaches) {
    float length = 0.0f;
    for (uint32_t i = 0; i < 3; ++i) shape.way[i] = LoadF(base, lamp + 72 + 16 * i), length += shape.way[i] * shape.way[i];
    shape.cos = LoadF(base, lamp + 932), shape.sin = LoadF(base, lamp + 940);
    // A cone that is not one (a scaled lamp, a right angle or more): the whole ball.
    shape.cone = std::abs(length - 1.0f) < 1e-3f && shape.cos > 0.01f && shape.sin > 0.0f &&
                 std::abs(shape.cos * shape.cos + shape.sin * shape.sin - 1.0f) < 1e-3f;
  }
  return true;
}

// FSceneView: +256 the matrix from the world to the screen, a row for each of x, y, z and 1.
void Look(const uint8_t* base, uint32_t view) {
  Now& now = t_now;
  float m[4][4];
  for (uint32_t i = 0; i < 16; ++i) m[i / 4][i % 4] = LoadF(base, view + 256 + 4 * i);
  View planes;
  planes.planes = 5;
  for (int i = 0; i < 4; ++i) {
    const float w = m[i][3] * 1.002f;  // a hair more than the screen
    planes.plane[0][i] = w + m[i][0], planes.plane[1][i] = w - m[i][0];
    planes.plane[2][i] = w + m[i][1], planes.plane[3][i] = w - m[i][1];
    planes.plane[4][i] = m[i][3];
  }
  now.view = view;
  now.reach.Set(now.shape, planes);
  now.everywhere.Set(now.shape, View{});
  std::fill(std::begin(now.object), std::end(now.object), 0u);
}

// FPrimitiveSceneInfo: +48 its middle, +60 half its size along each axis, +72 its radius.
bool Lit(const uint8_t* base, uint32_t object) {
  Now& now = t_now;
  if (!object) return true;
  const uint32_t slot = (object >> 4 ^ object >> 10) % Now::kKept;
  if (now.object[slot] == object) return now.lit[slot];
  Box box;
  const float spare = 1.0f + 0.02f * LoadF(base, object + 72);  // what moves may reach out of its box a little
  for (uint32_t i = 0; i < 3; ++i) {
    const float mid = LoadF(base, object + 48 + 4 * i), half = LoadF(base, object + 60 + 4 * i) + spare;
    box.low[i] = mid - half, box.high[i] = mid + half;
    if (!(half >= 0.0f) || !(box.low[i] <= box.high[i])) return true;  // not numbers
  }
  const bool lit = now.reach.Lights(box);
  if (!lit) ++(now.everywhere.Lights(box) ? now.unseen : now.dark);
  now.object[slot] = object, now.lit[slot] = lit;
  return lit;
}

// The fixed meshes of a lamp: three lists of materials, each material with its meshes. A mesh: +0 its number, whose bit in the
// view's map tells whether to draw it, +4 the FStaticMesh, and its +216 the object it is a part of.
void Fixed(PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*)) {
  Now& now = t_now;
  const uint32_t lists = ctx.r3.u32, view = ctx.r4.u32, map = ctx.r5.u32;
  if (!now.lamp) {
    original(ctx, base);
    return;
  }
  if (now.view != view) Look(base, view);
  // Each step from a material to an object's box is asked for at all of them before the next one is made: the memory is slow.
  using me2nx::ahead::Ask;
  const uint32_t bits = Load(base, map);
  t_map.clear(), t_found.clear();
  constexpr struct { uint32_t at, size; } kLists[] = {{4, 16}, {32, 28}, {60, 16}};
  for (const auto& list : kLists) {
    const uint32_t materials = Load(base, lists + list.at), count = Load(base, lists + list.at + 4);
    constexpr uint32_t kFar = 6;
    for (uint32_t m = 0; m < count && m < kFar; ++m) Ask(base, Load(base, materials + 4 * m) + 40, 32);
    for (uint32_t m = 0; m < count; ++m) {
      if (m + kFar < count) Ask(base, Load(base, materials + 4 * (m + kFar)) + 40, 32);
      const uint32_t material = Load(base, materials + 4 * m);
      const uint32_t meshes = Load(base, material + 40), used = Load(base, material + 64), places = Load(base, material + 68);
      for (uint32_t i = 0; i < places; i += 32) {
        uint32_t left = Load(base, used + i / 8);
        if (places - i < 32) left &= (1u << (places - i)) - 1u;
        for (; left; left &= left - 1) {
          const uint32_t entry = meshes + (i + uint32_t(std::countr_zero(left))) * list.size;
          Ask(base, entry);
          t_found.push_back({entry, material, 0, 0});
        }
      }
    }
  }
  const auto shown = [&](const Found& f, uint32_t& word, uint32_t& bit) {
    const uint32_t number = Load(base, f.entry);
    word = bits + (number >> 5) * 4, bit = 1u << (number & 31);
    return (Load(base, word) & bit) != 0;
  };
  uint32_t word, bit;
  size_t left = 0;
  for (const Found& f : t_found) {
    if (!shown(f, word, bit)) continue;
    const uint32_t mesh = Load(base, f.entry + 4);
    Ask(base, mesh + 216);
    t_found[left++] = {f.entry, f.link, mesh, 0};
  }
  t_found.resize(left);
  for (Found& f : t_found)
    if ((f.object = Load(base, f.mesh + 216))) Ask(base, f.object + 48, 28);
  me2nx::ahead::LookAhead* const ahead = me2nx::ahead::Begin();
  for (const Found& f : t_found) {
    if (Lit(base, f.object)) {
      ++now.drawn;
      if (ahead) ahead->Add(f.entry, f.link, {116, false});
    } else if (shown(f, word, bit)) {
      const uint32_t value = Load(base, word);
      t_map.push_back({word, value});
      Store(base, word, value & ~bit);
    }
  }
  me2nx::ahead::Draw(ahead, me2nx::ahead::kLamps, ctx, base, original);
  for (size_t i = t_map.size(); i-- > 0;) Store(base, t_map[i].at, t_map[i].value);
}

// The moving objects: TArray of FPrimitiveSceneInfo*. (+4 its count)
void Moving(uint8_t* base, uint32_t array) {
  const uint32_t list = Load(base, array), count = Load(base, array + 4);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t object = Load(base, list + 4 * i);
    t_lists.push_back({list + 4 * i, object});
    if (Lit(base, object)) Store(base, list + 4 * kept++, object);
  }
  t_lists.push_back({array + 4, count});
  Store(base, array + 4, kept);
  t_now.drawn += kept;
}

void Report() {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last = Clock::now();
  static uint64_t last_frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  const uint64_t frame = g_sa2_game_frames.load(std::memory_order_relaxed);
  const double frames = frame > last_frame ? double(frame - last_frame) : 1.0;
  Now& n = t_now;
  REXLOG_INFO("[me2nx-lights] a frame: {:.0f} lamps, {:.0f} meshes and objects drawn for them; left out: {:.0f} objects a lamp "
              "does not reach, {:.0f} it lights only out of view",
              n.lamps / frames, n.drawn / frames, n.dark / frames, n.unseen / frames);
  n.lamps = n.drawn = n.dark = n.unseen = 0;
  last = now, last_frame = frame;
}

}  // namespace

REX_HOOK_RAW(sub_826896E0) {
  const uint32_t renderer = ctx.r3.u32, lamp = ctx.r4.u32, group = ctx.r5.u32;
  Now& now = t_now;
  if (!REXCVAR_GET(me2nx_light_reach) || now.lamp || !Shape(base, lamp, now.shape)) {
    __imp__sub_826896E0(ctx, base);
    return;
  }
  now.lamp = lamp, now.view = 0;
  ++now.lamps;
  t_lists.clear();
  // The views (1776 bytes each), what is lit in each (+976: 116 bytes a lamp, whose number is its +244), by group (28 bytes).
  const uint32_t views = Load(base, renderer + 64), count = Load(base, renderer + 68);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t view = views + 1776 * i, seen = Load(base, view + 976) + 116 * Load(base, lamp + 244);
    if (!Load(base, seen) || !Load(base, seen + 28 * group + 28)) continue;  // as the game's function: not drawn in this view
    Look(base, view);
    Moving(base, seen + 28 * group + 4);
    Moving(base, seen + 28 * group + 16);
  }
  __imp__sub_826896E0(ctx, base);
  for (size_t i = t_lists.size(); i-- > 0;) Store(base, t_lists[i].at, t_lists[i].value);
  now.lamp = 0;
  Report();
}

REX_HOOK_RAW(sub_82346620) { Fixed(ctx, base, __imp__sub_82346620); }
REX_HOOK_RAW(sub_823266B8) { Fixed(ctx, base, __imp__sub_823266B8); }
