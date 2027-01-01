// ME2-NX (2027-01-01): while the thread that draws cannot keep up (me2nx_overload.h), a lamp does not light what it hardly changes.
//
// After the scene in colour, Unreal draws each lamp's light on top: every object the lamp can reach once more, for each lamp.
// In a wide fight that is a third to a half of some 2,400 draws a frame, 12 ms of that thread's 40 (run 15). Many of them add
// next to nothing: a dim lamp on what a bright one lights already, or on what is a few pixels large. me2nx_overload.h says
// what each shows. Leaving out what a lamp does not really reach (its ball and cone against the object's box) was tried first
// and is gone again: that was 0 to 3 objects a frame.
//
// sub_826896E0(renderer, lamp, group) draws one lamp for each view: first the fixed meshes, by material [the lamp's function 0
// of its group's lists: sub_82346620 and sub_823266B8 for lamps with a place, directional and sky light have others], of
// those whose bit is set in the view's map; then two lists of moving objects. The bits of what is left out are taken out of the
// map for the call, and so are those objects of the lists. What gets a third or two of the light is drawn in a second and
// third call of the same function, with that much of the lamp's colour: fixed meshes only, a moving object has all or nothing.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "me2nx_material_memo.h"
#include "me2nx_overload_state.h"

REXCVAR_DEFINE_INT32(me2nx_overload_lamp_size, 50, "ME2/CPU",
                     "At most: a lamp does not light an object when its part of the object's light, times the object's radius, is "
                     "less than this many thousandths of its distance")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_826896E0);
REX_EXTERN(__imp__sub_82346620);
REX_EXTERN(__imp__sub_823266B8);
REX_EXTERN(__imp__sub_8269FD38);
REX_EXTERN(__imp__sub_8269ECD0);

namespace {
using namespace me2nx::overload;

uint32_t Load(const uint8_t* base, uint32_t va) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va)); }
float LoadF(const uint8_t* base, uint32_t va) { return std::bit_cast<float>(Load(base, va)); }
void Store(uint8_t* base, uint32_t va, uint32_t v) { *reinterpret_cast<uint32_t*>(base + va) = __builtin_bswap32(v); }
void StoreF(uint8_t* base, uint32_t va, float v) { Store(base, va, std::bit_cast<uint32_t>(v)); }
void Ask(const uint8_t* base, uint32_t va) { __builtin_prefetch(base + va); }

// FLightSceneInfo: +72, +88, +104 where a spot looks, +176 its place, +208 its colour (with its brightness), +244 its number,
// +544 its radius, +552 its falloff, +932 and +936 a spot's cone [as sub_82343308 hands them to the shader]. Its function 4 is
// the test what it can reach, by which the lamps with a place are told: a point light's and a spot light's.
constexpr uint32_t kPointReaches = 0x82346480u, kSpotReaches = 0x82343048u, kColour = 208;

// Of the thread that draws, during one lamp.
struct OneLamp {
  uint32_t lamp = 0, number;  // lamp 0: this one is drawn whole
  Lamp shape;
  float eye[3], zoom, limit;
  bool counting;
};
OneLamp g_now;
bool g_inside = false;  // in a picture inside the picture: a mirror, a screen. It has its own eye, so nothing is remembered of it.
Lit g_lit;
Parts g_parts;
uint32_t g_last_dark = 0;  // the last frame in which an object lacked some of a lamp

std::vector<std::pair<uint32_t, uint32_t>> g_lists;  // what to put back: an address and its word
struct Found {
  uint32_t entry, next, part;  // a fixed mesh of the lamp; the memory the next step needs; how much of the lamp it gets
};
std::vector<Found> g_found;

bool Shape(const uint8_t* base, uint32_t lamp, Lamp& shape) {
  const uint32_t test = Load(base, Load(base, lamp) + 16);
  if (test != kPointReaches && test != kSpotReaches) return false;
  for (uint32_t i = 0; i < 3; ++i) shape.at[i] = LoadF(base, lamp + 176 + 4 * i);
  shape.radius = LoadF(base, lamp + 544), shape.falloff = LoadF(base, lamp + 552);
  shape.brightness = std::max({LoadF(base, lamp + kColour), LoadF(base, lamp + kColour + 4), LoadF(base, lamp + kColour + 8)});
  shape.spot = test == kSpotReaches;
  if (shape.spot) {
    for (uint32_t i = 0; i < 3; ++i) shape.forward[i] = LoadF(base, lamp + 72 + 16 * i);
    shape.outer = LoadF(base, lamp + 932), shape.widen = LoadF(base, lamp + 936);
  }
  return shape.radius > 0.0f && shape.brightness >= 0.0f;
}

// FSceneView: +384 where it is, its fourth number above 0 for a view from a point; +496 its zoom.
bool Look(const uint8_t* base, uint32_t view) {
  OneLamp& now = g_now;
  for (uint32_t i = 0; i < 3; ++i) now.eye[i] = LoadF(base, view + 384 + 4 * i);
  now.zoom = LoadF(base, view + 496);
  return LoadF(base, view + 396) > 0.0f && now.zoom > 0.0f;
}

// How many thirds of this lamp an object gets. FPrimitiveSceneInfo: +32 its number in the scene, +48 its middle, +60 half its
// size along each axis, +72 its radius.
uint32_t Part(const uint8_t* base, uint32_t object) {
  const OneLamp& now = g_now;
  if (!object) return 3;
  const uint32_t number = Load(base, object + 32), frame = FrameNumber();
  Lit::One* const lit = g_inside ? nullptr : g_lit.At(number, object, frame);
  ++g_lamps_all;
  uint32_t part;
  if (lit && lit->lamp == now.lamp) {  // another mesh of the same one
    part = lit->part;
  } else {
    Object o;
    for (uint32_t i = 0; i < 3; ++i) o.middle[i] = LoadF(base, object + 48 + 4 * i), o.half[i] = LoadF(base, object + 60 + 4 * i);
    o.radius = LoadF(base, object + 72);
    const Light light = LightOn(now.shape, o, now.eye);
    const float size = SizeOf(o, now.eye, now.zoom);
    const float shows = Shows(size, light.most, lit ? std::max(0.0f, lit->before - light.usual) : 0.0f);
    if (lit) {
      part = g_parts.Ask((now.number << 18 | number) + 1, frame, shows, now.limit, lit->known);
      lit->now += light.usual, lit->lamp = now.lamp, lit->part = uint8_t(part);
    } else {
      part = shows < now.limit ? 0 : 3;
    }
    if (now.counting) {
      g_lamps.Count(shows);
      if (!part) g_dark.Count(size);
    }
  }
  if (part < 3) g_last_dark = frame, ++(part ? g_lamps_part : g_lamps_out);
  return part;
}

// The fixed meshes of a lamp: three lists of materials, each material with its meshes. A mesh: +0 its number, whose bit in the
// view's map tells whether to draw it, +4 the FStaticMesh, and its +216 the object it is a part of.
void Fixed(PPCContext& ctx, uint8_t* base, void (*original)(PPCContext&, uint8_t*)) {
  const me2nx::material::MemoScope memo;
  if (!g_now.lamp) {
    original(ctx, base);
    return;
  }
  const uint64_t lists = ctx.r3.u64, second = ctx.r4.u64, map = ctx.r5.u64;
  const uint32_t bits = Load(base, ctx.r5.u32);
  // Each step from a mesh to its object is asked for at all of them before the next one is made: the memory is slow, and the
  // drawing needs most of it right after.
  g_found.clear();
  constexpr struct { uint32_t at, size; } kLists[] = {{4, 16}, {32, 28}, {60, 16}};
  for (const auto& list : kLists) {
    const uint32_t materials = Load(base, ctx.r3.u32 + list.at), count = Load(base, ctx.r3.u32 + list.at + 4);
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
          g_found.push_back({entry, 0, 3});
        }
      }
    }
  }
  size_t shown = 0;
  for (const Found& f : g_found) {
    const uint32_t number = Load(base, f.entry);
    if (!(Load(base, bits + (number >> 5) * 4) >> (number & 31) & 1)) continue;
    const uint32_t mesh = Load(base, f.entry + 4);
    Ask(base, mesh + 216);
    g_found[shown++] = {f.entry, mesh, 3};
  }
  g_found.resize(shown);
  for (Found& f : g_found)
    if ((f.next = Load(base, f.next + 216))) Ask(base, f.next + 48), Ask(base, f.next + 72);
  uint32_t parts = 0;  // a bit for each part that is in use
  for (Found& f : g_found) parts |= 1u << (f.part = Part(base, f.next));
  // Every one of these had its bit in the map: first all but the whole ones lose it, at the end they have it again.
  const auto show = [&](uint32_t part, bool on) {
    for (const Found& f : g_found) {
      if (f.part != part) continue;
      const uint32_t number = Load(base, f.entry), word = bits + (number >> 5) * 4, bit = 1u << (number & 31);
      Store(base, word, on ? Load(base, word) | bit : Load(base, word) & ~bit);
    }
  };
  for (uint32_t part = 0; part < 3; ++part)
    if (parts >> part & 1) show(part, false);
  original(ctx, base);
  uint64_t drawn = ctx.r3.u64;
  if (parts & 6) {
    show(3, false);
    const uint32_t colour = g_now.lamp + kColour;
    const float whole[3] = {LoadF(base, colour), LoadF(base, colour + 4), LoadF(base, colour + 8)};
    for (uint32_t part = 1; part < 3; ++part) {
      if (!(parts >> part & 1)) continue;
      show(part, true);
      for (uint32_t i = 0; i < 3; ++i) StoreF(base, colour + 4 * i, whole[i] * float(part) / 3.0f);
      ctx.r3.u64 = lists, ctx.r4.u64 = second, ctx.r5.u64 = map;
      original(ctx, base);
      drawn |= ctx.r3.u64;
      show(part, false);
    }
    for (uint32_t i = 0; i < 3; ++i) StoreF(base, colour + 4 * i, whole[i]);
  }
  for (uint32_t part = 0; part < 4; ++part)
    if (part < 3 ? parts >> part & 1 : (parts & 6) != 0) show(part, true);
  ctx.r3.u64 = drawn;
}

// The moving objects: TArray of FPrimitiveSceneInfo*. (+4 its count)
void Moving(uint8_t* base, uint32_t array) {
  const uint32_t list = Load(base, array), count = Load(base, array + 4);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t object = Load(base, list + 4 * i);
    g_lists.push_back({list + 4 * i, object});
    if (Part(base, object)) Store(base, list + 4 * kept++, object);
  }
  g_lists.push_back({array + 4, count});
  Store(base, array + 4, kept);
}

}  // namespace

REX_HOOK_RAW(sub_826896E0) {
  static const float most = float(REXCVAR_GET(me2nx_overload_lamp_size)) / 1000.0f;
  const uint32_t renderer = ctx.r3.u32, lamp = ctx.r4.u32, group = ctx.r5.u32;
  OneLamp& now = g_now;
  now.limit = most * me2nx::overload::Now(), now.counting = Counting();
  // With time to spare everything is drawn, once what is dark has come back by its steps.
  const bool on = now.limit > 0.0f || now.counting || FrameNumber() - g_last_dark < 3;
  // One view only, as in the whole game: what is left out is by its eye.
  const uint32_t view = Load(base, renderer + 64), views = Load(base, renderer + 68);
  if (!on || now.lamp || views != 1 || !Look(base, view) || !Shape(base, lamp, now.shape)) {
    __imp__sub_826896E0(ctx, base);
    return;
  }
  now.lamp = lamp, now.number = Load(base, lamp + 244);
  g_lists.clear();
  // What of the lamp is seen in the view (+976: 116 bytes a lamp, by its number), by group (28 bytes).
  const uint32_t seen = Load(base, view + 976) + 116 * now.number;
  if (Load(base, seen) && Load(base, seen + 28 * group + 28)) {  // as the game's function: else it is not drawn
    Moving(base, seen + 28 * group + 4);
    Moving(base, seen + 28 * group + 16);
  }
  __imp__sub_826896E0(ctx, base);
  for (size_t i = g_lists.size(); i-- > 0;) Store(base, g_lists[i].first, g_lists[i].second);
  now.lamp = 0;
}

REX_HOOK_RAW(sub_82346620) { Fixed(ctx, base, __imp__sub_82346620); }
REX_HOOK_RAW(sub_823266B8) { Fixed(ctx, base, __imp__sub_823266B8); }

// The order to draw the scene, of the game's thread to the one that draws: the pictures inside the picture [sub_8269ECD0], then
// the picture. While it is carried out no other order is, and so no material changes.
REX_HOOK_RAW(sub_8269FD38) {
  const me2nx::material::MemoScene scene;
  __imp__sub_8269FD38(ctx, base);
}
REX_HOOK_RAW(sub_8269ECD0) {
  g_inside = true;
  __imp__sub_8269ECD0(ctx, base);
  g_inside = false;
}
