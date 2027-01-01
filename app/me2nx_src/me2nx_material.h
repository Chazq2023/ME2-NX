// ME2-NX (2027-01-01): what the drawing thread does for each material it draws with, natively: the material's colours and
// numbers into the pixel shader's constants, its textures with their filters. Where much is in view that was the largest
// piece of the game's own code on that thread, which is the limit there (run 11: 5.7 of 37 ms).
//
// The console's Direct3D keeps all of that in the device's own memory, which the game's linker wrote out at each place
// where it is set: every texture is some fifty loads and stores of the same six words. Here they are read once and
// written once; the memory afterwards is the same, bit by bit (tools/tests/native_ref).
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>

namespace me2nx::material {

inline uint32_t Load(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}
inline uint32_t Load16(const uint8_t* base, uint32_t va) {
  uint16_t v;
  std::memcpy(&v, base + va, 2);
  return __builtin_bswap16(v);
}
inline void Store(uint8_t* base, uint32_t va, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}
inline void Or64(uint8_t* base, uint32_t va, uint64_t bits) {
  uint64_t v;
  std::memcpy(&v, base + va, 8);
  v |= __builtin_bswap64(bits);
  std::memcpy(base + va, &v, 8);
}

constexpr uint32_t kDevice = 0x833C072C;  // where the game keeps its IDirect3DDevice9*

// The two kinds of shader in the device: where its constants begin, and its mask of changed ones (a bit for four, the
// first at the top).
struct Stage {
  uint32_t constants, changed;
};
constexpr Stage kVertex{120 * 16, 0}, kPixel{376 * 16, 8};

// Where a shader's constant goes: its first vector and how many bytes.
struct Place {
  uint32_t first = 0;
  int32_t bytes = 0;
};
inline Place PlaceOf(const uint8_t* base, uint32_t parameter, int32_t size, uint32_t element = 0) {
  const int32_t bytes = std::min(int32_t(Load16(base, parameter + 4)) - int32_t(element * 16), size);
  return {(Load16(base, parameter + 2) + element * 16) >> 4, bytes};
}
template <const Stage& kStage>
inline void SetPlace(uint8_t* base, Place p, const void* from) {
  if (p.bytes <= 0) return;
  const uint32_t count = uint32_t(p.bytes + 15) >> 4, device = Load(base, kDevice);
  uint8_t* const to = base + device + kStage.constants + p.first * 16;
  std::memmove(to, from, uint32_t(p.bytes));
  if (p.bytes & 15) std::memset(to + p.bytes, 0, 16 - (p.bytes & 15));  // (the game: some of it zeros, some left from before)
  const uint32_t low = p.first >> 2, high = (p.first + count - 1) >> 2;
  Or64(base, device + kStage.changed, uint64_t(int64_t(1ull << 63) >> (high - low)) >> low);
}
// A shader's constant gets its value: `parameter` is an FShaderParameter (+2 its place in bytes, +4 how many it takes, 0 for
// one the shader does not have), `from` the value of `size` bytes. `element`: for an array, which of its vectors.
template <const Stage& kStage>
inline void SetConstant(uint8_t* base, uint32_t parameter, uint32_t from, int32_t size, uint32_t element = 0) {
  SetPlace<kStage>(base, PlaceOf(base, parameter, size, element), base + from);
}

// rlwimi: the bits of `mask` from `v` turned left by `turn`, the rest stays.
inline uint32_t Insert(uint32_t into, uint32_t v, int turn, uint32_t mask) {
  return (into & ~mask) | (std::rotl(v, turn) & mask);
}

// RHISetSamplerState [sub_827CC480(the sampler's number, the filters, the texture)], with Direct3D's part of it. False: the
// texture that was there before needs a mark in the GPU's list of commands, which the game's own code makes (it does not
// happen with this renderer, which never lets the game build such lists for its own textures).
inline bool SetTexture(uint8_t* base, uint32_t sampler, uint32_t filters, uint32_t rhi_texture) {
  const uint32_t device = Load(base, kDevice), texture = Load(base, rhi_texture + 8);
  const uint32_t place = device + (sampler + 3138) * 4, before = Load(base, place);
  if (before) {
    const uint32_t list = Load(base, device + 10908);
    if (!list && (Load(base, device + 10912) & Load(base, before))) return false;
  }
  const uint32_t at = device + (sampler + 48) * 24;
  uint32_t d[6];
  for (int i = 0; i < 6; ++i) d[i] = Load(base, at + 4 * i);
  const uint8_t* const own = base + device + sampler;  // what the device allows each sampler

  if (texture) {  // D3DDevice_SetTexture [sub_82A8AE30]: the texture's own words, with what belongs to the sampler left as it is
    uint32_t t[6];
    for (int i = 0; i < 6; ++i) t[i] = Load(base, texture + 28 + 4 * i);
    const auto address = [](uint32_t v) { return ((v >> 20) + 512) & 0x1000; };  // the GPU's view of physical memory
    d[0] = Insert(t[0], d[0], 0, 0x003FFC00);
    d[1] = Insert(address(t[1]) + (t[1] & 0x1FFFFFFF), d[1], 0, 0x00000800);
    d[2] = t[2];
    d[3] = Insert(t[3], d[3], 0, 0x7FF80000);
    const uint32_t most = std::max((t[4] >> 2) & 15, uint32_t(own[11958])), least = std::min((t[4] >> 6) & 15, uint32_t(own[11984]));
    d[4] = Insert(Insert(Insert(t[4], d[4], 0, 0xFFFFFC03), most, 2, 0x3C), least, 6, 0x3C0);
    d[5] = Insert(address(t[5]) + (t[5] & 0x1FFFFE00), d[5], 0, 0x000001FF);
  }
  Store(base, place, texture);
  if (before)
    if (const uint32_t list = Load(base, device + 10908)) Store(base, before + 8, list);

  // D3DSAMP_MINFILTER [sub_82A8D128] and D3DSAMP_MAGFILTER [sub_82A8CF80]: a filter above 3 is an anisotropic one.
  const uint32_t aniso = Load(base, 0x82247798 + own[11932] * 4u), bias = own[12010];
  const auto filter = [&](uint32_t v, int other, int mine, int shift, int turn, uint32_t field) {
    const uint32_t high = v >> 2, rest = ((d[4] >> other) & 1) | high;
    const uint32_t x = ((aniso & ~(rest - 1)) << shift) | high | v;
    d[4] = Insert(d[4], high, mine, 1u << mine);
    d[3] = Insert(Insert(d[3], x, turn, field), x, turn, 0x0E000000);
    const uint32_t w = Insert(Insert(d[3], d[3], 31, 0x0007FFFF), d[3], 31, 0x7FF00000), keep = (bias >> 2) - 1;
    d[4] = Insert((std::rotl(w, 13) & 0xFFF & keep) + (bias & ~keep), d[4], 0, 0xFFFFFFFC);
  };
  filter(Load(base, filters + 4), 11, 10, 6, 19, 0x00180000);
  filter(Load(base, filters + 8), 10, 11, 4, 21, 0x00600000);

  d[3] = Insert(d[3], Load(base, filters + 12), 23, 0x01800000);  // between mip levels
  d[0] = Insert(d[0], Load(base, filters + 16), 10, 0x00001C00);  // outside the picture: U, V, W
  d[0] = Insert(d[0], Load(base, filters + 20), 13, 0x0000E000);
  d[0] = Insert(d[0], Load(base, filters + 24), 16, 0x00070000);
  d[5] |= 24;
  for (int i = 0; i < 6; ++i) Store(base, at + 4 * i, d[i]);
  Or64(base, device + 24, (1ull << 63) >> ((sampler + 32) & 127));
  return true;
}

// FMaterialPixelShaderParameters::Set [sub_825DD2C0(the shader's parameters, the FMaterialRenderContext)]. The context: +0 the
// material (FMaterialRenderProxy), +12 the view. `call(object, offset, a, b)` calls the function at `offset` of the object's
// table with (object, a, b) and gives its answer; `scratch` is 16 bytes of the guest's stack for what it writes.
// `set_texture(sampler, filters, texture)`; `scene(parameters, view)`: FSceneTextureShaderParameters::Set [sub_826A3A88].
struct Lists {
  uint32_t numbers, colours, flat, cubes;  // the four lists of expressions in the resource: data, and + 4 how many
};
constexpr Lists kLists{72, 60, 84, 96};

// What SetMaterial found, for the next time the same shader gets the same material in one order to draw the scene
// (me2nx_material_memo.h).
class Memo {
 public:
  struct Number {
    Place place;
    uint8_t value[16];  // as in the guest's memory
  };
  struct Texture {
    uint32_t sampler, filters, texture;
  };
  struct One {
    uint32_t scene = 0, parameters = 0, context[4] = {};  // what it is of; scene 0: nothing
    uint32_t resource = 0, numbers = 0, textures = 0;      // how many
    bool gamma = false;
    Number* number = nullptr;
    Texture* texture = nullptr;
  };
  // The one of these, or one to fill in that is not of them yet.
  One& At(const uint8_t* base, uint32_t scene, uint32_t parameters, uint32_t context, bool& found) {
    if (scene != scene_) scene_ = scene, used_ = 0;
    uint32_t c[4];
    for (int i = 0; i < 4; ++i) c[i] = Load(base, context + 4 * i);
    One& o = all_[((c[0] >> 4) * 2654435761u ^ (parameters >> 3) * 2246822519u) >> (32 - kBits)];
    found = o.scene == scene && o.parameters == parameters && !std::memcmp(o.context, c, sizeof(c));
    if (!found) o = {0, parameters, {c[0], c[1], c[2], c[3]}};
    return o;
  }
  // While one is filled in: first all its numbers, then all its textures. 0: no more room, and it will not be kept.
  template <typename T>
  T* Add(One& o) {
    const uint32_t at = (used_ + alignof(T) - 1) & ~uint32_t(alignof(T) - 1);
    if (o.parameters == 0 || at + sizeof(T) > sizeof(pool_)) return o.parameters = 0, nullptr;
    used_ = at + uint32_t(sizeof(T));
    return reinterpret_cast<T*>(pool_ + at);
  }
  void Keep(One& o, uint32_t scene) { o.scene = o.parameters ? scene : 0; }

 private:
  static constexpr int kBits = 10;
  One all_[1 << kBits];
  uint32_t scene_ = 0, used_ = 0;
  alignas(16) uint8_t pool_[192 * 1024];
};

template <typename Call, typename SetTex, typename Scene>
inline void SetMaterial(uint8_t* base, uint32_t parameters, uint32_t context, uint32_t scratch, Call&& call, SetTex&& set_texture,
                        Scene&& scene, Memo* memo = nullptr, uint32_t memo_scene = 0) {
  const uint32_t view = Load(base, context + 12);
  const auto rest = [&](uint32_t resource, bool gamma) {
    if (resource) {
      SetConstant<kPixel>(base, parameters + 30, view + 64, 64);
      SetConstant<kPixel>(base, parameters + 36, view + 320, 64);
      SetConstant<kPixel>(base, parameters + 42, view + 256, 64);
      SetConstant<kPixel>(base, parameters + 48, view + 384, 16);
      if (gamma) {
        const float of = std::bit_cast<float>(Load(base, Load(base, view) + 56));
        Store(base, scratch, std::bit_cast<uint32_t>(1.0f / of));
        SetConstant<kPixel>(base, parameters + 84, scratch, 4);
      }
    }
    // The scene's colour and depth, for a material that reads them (two FShaderResourceParameter: +2 how many).
    if (Load16(base, parameters + 54 + 2) | Load16(base, parameters + 54 + 8)) scene(parameters + 54, view);
  };
  Memo::One* one = nullptr;
  if (memo) {
    bool found;
    one = &memo->At(base, memo_scene, parameters, context, found);
    if (found) {
      for (uint32_t i = 0; i < one->numbers; ++i) SetPlace<kPixel>(base, one->number[i].place, one->number[i].value);
      for (uint32_t i = 0; i < one->textures; ++i) set_texture(one->texture[i].sampler, one->texture[i].filters, one->texture[i].texture);
      rest(one->resource, one->gamma);
      return;
    }
  }
  const uint32_t material = Load(base, context);
  const uint32_t resource = call(material, 0, material, 0);  // FMaterialRenderProxy::GetMaterial: an FMaterialResource, or 0
  const auto expression = [&](uint32_t list, uint32_t index) -> uint32_t {
    if (!resource || int32_t(index) >= int32_t(Load(base, resource + list + 4))) return 0;
    return Load(base, Load(base, resource + list) + index * 4);
  };
  // +0 the numbers and colours, +12 the textures: 16 bytes each: what it is, +4 its number in the list, +8 its place.
  for (uint32_t i = 0; int32_t(i) < int32_t(Load(base, parameters + 4)); ++i) {
    const uint32_t p = Load(base, parameters) + i * 16, kind = base[p];
    if (kind != 8 && kind != 15) continue;
    const bool colour = kind == 8;
    if (const uint32_t e = expression(colour ? kLists.colours : kLists.numbers, Load(base, p + 4))) {
      call(e, 12, context, scratch);  // FMaterialUniformExpression::GetNumberValue
    } else {
      const float none[2][4] = {{0, 0, 0, 1}, {5, 0, 5, 1}};  // the engine's: black, and a glaring pink for a colour
      for (uint32_t k = 0; k < 4; ++k) Store(base, scratch + 4 * k, std::bit_cast<uint32_t>(none[colour][k]));
    }
    const Place place = PlaceOf(base, p + 8, colour ? 16 : 4);
    SetPlace<kPixel>(base, place, base + scratch);
    if (one && place.bytes > 0)
      if (Memo::Number* const n = memo->Add<Memo::Number>(*one)) {
        if (!one->numbers++) one->number = n;
        n->place = place, std::memcpy(n->value, base + scratch, 16);
      }
  }
  for (uint32_t i = 0; int32_t(i) < int32_t(Load(base, parameters + 16)); ++i) {
    const uint32_t p = Load(base, parameters + 12) + i * 16, kind = base[p];
    if (kind != 16 && kind != 32) continue;
    const bool cube = kind == 32;
    const uint32_t none = cube ? 0x833DD760 : 0x833DD73C;  // the engine's own white ones
    uint32_t t = 0;
    const uint32_t e = expression(cube ? kLists.cubes : kLists.flat, Load(base, p + 4));
    if (!e) t = Load(base, none);
    if (!t && e) {
      Store(base, scratch, 0);
      call(e, 16, context, scratch);  // ... GetTextureValue
      t = Load(base, scratch);
      if (!t) t = Load(base, none);
    }
    if (!Load16(base, p + 10)) continue;
    std::memcpy(base + t + 28, base + 0x833D7020, 8);  // FTexture: when it was last needed, for the streaming
    const uint32_t sampler = Load16(base, p + 8), filters = Load(base, t + 24), texture = Load(base, t + 20);
    set_texture(sampler, filters, texture);
    if (one)
      if (Memo::Texture* const kept = memo->Add<Memo::Texture>(*one)) {
        if (!one->textures++) one->texture = kept;
        *kept = {sampler, filters, texture};
      }
  }
  const bool gamma = resource && call(resource, 96, 0, 0);
  if (one) one->resource = resource, one->gamma = gamma, memo->Keep(*one, memo_scene);
  rest(resource, gamma);
}

}  // namespace me2nx::material
