// ME2-NX (2027-01-01): while the thread that draws cannot keep up (me2nx_overload.h), a lamp does not light what shows it least.
//
// After the scene in colour, Unreal draws each lamp's light on top: every object the lamp can reach once more, for each lamp.
// In a wide fight that is a third to a half of some 2,400 draws a frame, 12 ms of that thread's 40 (run 15). Most of these
// objects are small and far, or at the edge of a dim lamp. Leaving out what a lamp does not really reach (its ball and cone
// against the object's box) was tried first and is gone again: that was 0 to 3 objects a frame.
//
// sub_826896E0(renderer, lamp, group) draws one lamp for each view: first the fixed meshes, by material [the lamp's function 0
// of its group's lists: sub_82346620 and sub_823266B8 for lamps with a place, directional and sky light have others], of
// those whose bit is set in the view's map; then two lists of moving objects. The bits of what is left out are taken out of the
// map for the call, and so are those objects of the lists.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_overload_state.h"

REXCVAR_DEFINE_INT32(me2nx_overload_lamp_size, 70, "ME2/CPU",
                     "At most: a lamp does not light objects whose radius, times the root of the light's strength there, is less "
                     "than this many thousandths of their distance")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_826896E0);
REX_EXTERN(__imp__sub_82346620);
REX_EXTERN(__imp__sub_823266B8);

namespace {
using namespace me2nx::overload;

uint32_t Load(const uint8_t* base, uint32_t va) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va)); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }
void Ask(const uint8_t* base, uint32_t va) { __builtin_prefetch(base + va); }

// FLightSceneInfo: +176 its place, +208 its colour (with its brightness), +544 its radius, +552 its falloff. Its function 4 is
// the test what it can reach, by which the lamps with a place are told: a point light's and a spot light's.
constexpr uint32_t kPointReaches = 0x82346480u, kSpotReaches = 0x82343048u;

// Of the thread that draws, during one lamp.
struct OneLamp {
  uint32_t lamp = 0;  // 0: this one is drawn whole
  Lamp shape;
  float eye[3], zoom, limit;
  bool counting;
  // The last objects asked about: several meshes of one are often on different lists.
  static constexpr uint32_t kKept = 64;
  uint32_t object[kKept];
  float size[kKept];
  bool out[kKept];
};
thread_local OneLamp t_now;
LeftOut<13> g_left_out;

struct Change {
  uint32_t at, value;
};
thread_local std::vector<Change> t_map, t_lists;  // what to put back

struct Found {
  uint32_t entry, next;  // a fixed mesh of the lamp; the memory the next step needs
};
thread_local std::vector<Found> t_found;

bool Shape(const uint8_t* base, uint32_t lamp, Lamp& shape) {
  const uint32_t test = Load(base, Load(base, lamp) + 16);
  if (test != kPointReaches && test != kSpotReaches) return false;
  for (uint32_t i = 0; i < 3; ++i) shape.at[i] = LoadF(base, lamp + 176 + 4 * i);
  shape.radius = LoadF(base, lamp + 544), shape.falloff = LoadF(base, lamp + 552);
  shape.brightness = std::max({LoadF(base, lamp + 208), LoadF(base, lamp + 212), LoadF(base, lamp + 216)});
  return shape.radius > 0.0f && shape.brightness >= 0.0f;
}

// FSceneView: +384 where it is, its fourth number above 0 for a view from a point; +496 its zoom.
bool Look(const uint8_t* base, uint32_t view) {
  OneLamp& now = t_now;
  for (uint32_t i = 0; i < 3; ++i) now.eye[i] = LoadF(base, view + 384 + 4 * i);
  now.zoom = LoadF(base, view + 496);
  return LoadF(base, view + 396) > 0.0f && now.zoom > 0.0f;
}

// FPrimitiveSceneInfo: +48 its middle, +60 half its size along each axis, +72 its radius.
bool Out(const uint8_t* base, uint32_t object) {
  OneLamp& now = t_now;
  if (!object) return false;
  const uint32_t slot = (object >> 4 ^ object >> 10) % OneLamp::kKept;
  if (now.object[slot] != object) {
    Object o;
    for (uint32_t i = 0; i < 3; ++i) o.middle[i] = LoadF(base, object + 48 + 4 * i), o.half[i] = LoadF(base, object + 60 + 4 * i);
    o.radius = LoadF(base, object + 72);
    now.object[slot] = object, now.size[slot] = LampSize(now.shape, o, now.eye, now.zoom);
    now.out[slot] = now.limit > 0.0f && g_left_out.Ask(now.lamp * 31u ^ object, now.size[slot], now.limit);
  }
  if (now.counting) g_lamps.Count(now.size[slot]);
  g_lamps_out += now.out[slot];
  return now.out[slot];
}

// The fixed meshes of a lamp: three lists of materials, each material with its meshes. A mesh: +0 its number, whose bit in the
// view's map tells whether to draw it, +4 the FStaticMesh, and its +216 the object it is a part of.
void Fixed(PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*)) {
  if (!t_now.lamp) {
    original(ctx, base);
    return;
  }
  const uint32_t lists = ctx.r3.u32, bits = Load(base, ctx.r5.u32);
  // Each step from a mesh to its object is asked for at all of them before the next one is made: the memory is slow, and the
  // drawing needs most of it right after.
  t_map.clear(), t_found.clear();
  constexpr struct { uint32_t at, size; } kLists[] = {{4, 16}, {32, 28}, {60, 16}};
  for (const auto& list : kLists) {
    const uint32_t materials = Load(base, lists + list.at), count = Load(base, lists + list.at + 4);
    for (uint32_t m = 0; m < count; ++m) {
      if (m + 4 < count) Ask(base, Load(base, materials + 4 * (m + 4)) + 40);
      const uint32_t material = Load(base, materials + 4 * m);
      const uint32_t meshes = Load(base, material + 40), used = Load(base, material + 64), places = Load(base, material + 68);
      for (uint32_t i = 0; i < places; i += 32) {
        uint32_t left = Load(base, used + i / 8);
        if (places - i < 32) left &= (1u << (places - i)) - 1u;
        for (; left; left &= left - 1) {
          const uint32_t entry = meshes + (i + uint32_t(std::countr_zero(left))) * list.size;
          Ask(base, entry);
          t_found.push_back({entry, 0});
        }
      }
    }
  }
  size_t shown = 0;
  for (const Found& f : t_found) {
    const uint32_t number = Load(base, f.entry);
    if (!(Load(base, bits + (number >> 5) * 4) >> (number & 31) & 1)) continue;
    const uint32_t mesh = Load(base, f.entry + 4);
    Ask(base, mesh + 216);
    t_found[shown++] = {f.entry, mesh};
  }
  t_found.resize(shown);
  for (Found& f : t_found)
    if ((f.next = Load(base, f.next + 216))) Ask(base, f.next + 48), Ask(base, f.next + 72);
  for (const Found& f : t_found) {
    if (!Out(base, f.next)) continue;
    const uint32_t number = Load(base, f.entry), word = bits + (number >> 5) * 4, value = Load(base, word);
    t_map.push_back({word, value});
    Store(base, word, value & ~(1u << (number & 31)));
  }
  original(ctx, base);
  for (size_t i = t_map.size(); i-- > 0;) Store(base, t_map[i].at, t_map[i].value);
}

// The moving objects: TArray of FPrimitiveSceneInfo*. (+4 its count)
void Moving(uint8_t* base, uint32_t array) {
  const uint32_t list = Load(base, array), count = Load(base, array + 4);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t object = Load(base, list + 4 * i);
    t_lists.push_back({list + 4 * i, object});
    if (!Out(base, object)) Store(base, list + 4 * kept++, object);
  }
  t_lists.push_back({array + 4, count});
  Store(base, array + 4, kept);
}

}  // namespace

REX_HOOK_RAW(sub_826896E0) {
  static const float most = float(REXCVAR_GET(me2nx_overload_lamp_size)) / 1000.0f;
  const uint32_t renderer = ctx.r3.u32, lamp = ctx.r4.u32, group = ctx.r5.u32;
  OneLamp& now = t_now;
  now.limit = most * me2nx::overload::Now(), now.counting = Counting();
  // One view only, as in the whole game: what is left out is by its eye.
  const uint32_t view = Load(base, renderer + 64), views = Load(base, renderer + 68);
  if (!(now.limit > 0.0f || now.counting) || now.lamp || views != 1 || !Look(base, view) || !Shape(base, lamp, now.shape)) {
    __imp__sub_826896E0(ctx, base);
    return;
  }
  now.lamp = lamp;
  std::fill(std::begin(now.object), std::end(now.object), 0u);
  t_lists.clear();
  // What of the lamp is seen in the view (+976: 116 bytes a lamp, whose number is its +244), by group (28 bytes).
  const uint32_t seen = Load(base, view + 976) + 116 * Load(base, lamp + 244);
  if (Load(base, seen) && Load(base, seen + 28 * group + 28)) {  // as the game's function: else it is not drawn
    Moving(base, seen + 28 * group + 4);
    Moving(base, seen + 28 * group + 16);
  }
  __imp__sub_826896E0(ctx, base);
  for (size_t i = t_lists.size(); i-- > 0;) Store(base, t_lists[i].at, t_lists[i].value);
  now.lamp = 0;
}

REX_HOOK_RAW(sub_82346620) { Fixed(ctx, base, __imp__sub_82346620); }
REX_HOOK_RAW(sub_823266B8) { Fixed(ctx, base, __imp__sub_823266B8); }
