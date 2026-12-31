// ME1-NX (2026-12-31): the names of the properties an object lets a cutscene or an effect animate, kept for its class.
//
// sub_8244BD40(object, TArray<FName>* out) appends the names of all "interp" properties of the object's class, of the
// class's components ("Component.Property") and of its structures ("Structure.Property"). It walks every property of the
// class to find them and makes each name anew: text put together, then looked up in the table of names. Mass Effect's
// weapon effects (sub_829524E0) ask for it once an object they touch, in every frame while a shot's effect lives: 1.8 to
// 2 ms a frame of firing on the Presidium (run 26), for the same list each time.
//
// The list depends on the class alone, so it is made once a class. An address is not enough to know a class by: levels
// come and go, and another one may be where it was. Its number, name, parent, first property and components are compared
// too, and each kCheck-th time the game makes the list again and both are compared.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace me2nx {

class PropertyNames {
 public:
  using Names = std::vector<uint64_t>;  // FNames as they are in the console's memory
  static constexpr uint32_t kCheck = 256;
  static constexpr size_t kClasses = 512;

  struct Class {
    uint32_t index = 0, children = 0, parent = 0, components = 0, count = 0, hash = 0;
    uint64_t name = 0;
    uint32_t uses = 0;
    bool known = false;
    Names names;
  };

  // The entry of the class at `address`; not `known` when it has to be made: the first time, or it is another class.
  Class& Of(const uint8_t* base, uint32_t address) {
    if (classes_.size() >= kClasses && !classes_.count(address)) classes_.clear();
    Class& c = classes_[address];
    Class now;
    now.index = Load(base, address + 4);
    now.name = uint64_t(Load(base, address + 44)) << 32 | Load(base, address + 48);
    now.parent = Load(base, address + 60);
    now.children = Load(base, address + 76);
    now.components = Load(base, address + 296);
    now.count = Load(base, address + 300);
    now.hash = 2166136261u;
    for (uint32_t i = 0; i < now.count && i < 256; ++i)
      now.hash = (now.hash ^ Load(base, now.components + 16 * i + 12)) * 16777619u;
    if (!c.known || c.index != now.index || c.name != now.name || c.parent != now.parent || c.children != now.children ||
        c.components != now.components || c.count != now.count || c.hash != now.hash)
      c = std::move(now);
    return c;
  }
  void Forget() { classes_.clear(); }  // for the test

 private:
  static uint32_t Load(const uint8_t* base, uint32_t va) {
    return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + va));
  }
  std::unordered_map<uint32_t, Class> classes_;
};

}  // namespace me2nx
