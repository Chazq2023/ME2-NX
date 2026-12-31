// ME1-NX (2026-12-30): the reachability pass of Unreal's garbage collection, natively and on several cores
// (me2nx_native_cpu.cpp has the hook and why). No game or SDK headers, so that the test (tools/tests/native_cpu) builds
// it alone and compares it with the game's own PowerPC code.
//
// WHAT THE GAME DOES [sub_82302410(array, keep flags)], from its code
//   Every object after the ones that are never collected is marked unreachable, except the root set and those with the
//   keep flags, which go into the array. Then, for each object in the array: its virtual AddReferencedObjects (which adds
//   to the array), and every reference its class's token stream names; one that was still marked unreachable loses the
//   mark and joins the array. A reference to an object that is pending kill is set to null instead.
//   Afterwards [in sub_82302CF0] every object is looked at once more for those still marked.
//   The result does not depend on the order in which the objects are followed.
//
// WHAT IS DIFFERENT HERE
//   In the first level that is 64,500 objects and 358,000 references, 50 to 55 ms on one core, nearly all of it waiting
//   for memory. Here the game's thread and up to three helpers share it:
//   - roots: the list of objects in blocks; whoever is free takes the next one.
//   - marking: each has its own list of objects to follow; one that runs out takes from a common pool, which those with
//     plenty fill when it is empty. Marks are single bytes and are only ever taken away, so two that reach the same object
//     at the same moment both follow it, which costs time and changes nothing.
//   - the last look: blocks again; what is still unreachable comes back as a list.
//   A class's token stream is turned into a plan once a pass (the offsets of its references, its arrays, and where its
//   nested parts begin). An object waits a few steps between being named and being read, with a prefetch at each stage.
//   The game's own code (AddReferencedObjects, IsPendingKill of an unusual class, a class's token stream) only ever runs
//   on the game's thread.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace me2nx {

struct GcGlobals {
  uint32_t first = 0;                               // the first object that can be collected
  uint32_t permanent_low = 0, permanent_high = 0;   // the permanent pool: never followed (both ends included)
  uint32_t class_class = 0;                         // the UClass of UClass itself
  uint64_t keep = 0;
  // The virtuals known here: IsPendingKill at +56 of a plain object, an actor and a component; the AddReferencedObjects
  // at +216 that does nothing.
  uint32_t plain_kill = 0, actor_kill = 0, component_kill = 0, no_references = 0;
};

struct GcCounts {
  uint32_t seen = 0, followed = 0, references = 0, cleared = 0, own_code = 0;
  void Add(const GcCounts& c) {
    seen += c.seen, followed += c.followed, references += c.references, cleared += c.cleared, own_code += c.own_code;
  }
};

// The object's flags are 64 bits, big-endian, at +8. The bits used here, by byte.
constexpr uint32_t kGcFlagKillByte = 8, kGcFlagKill = 0x20;          // 1 << 61: pending kill
constexpr uint32_t kGcFlagLostByte = 11, kGcFlagLost = 0x02;         // 1 << 33: unreachable
constexpr uint32_t kGcFlagRootByte = 14, kGcFlagRoot = 0x40;         // 1 << 14: root set
constexpr uint32_t kGcFlagTokensByte = 14, kGcFlagTokens = 0x10;     // 1 << 12: the class's token stream is built

// Waiting for another of the pass's threads: looks again at once for some 10 us, then sleeps a little between looks. The
// sleep is needed, not a courtesy: the console's system never takes a core from a thread for one of a lower priority. One
// that was interrupted here while it held a lock (the memory allocator's) would never give it back to the thread that
// everyone here waits for.
class GcWait {
 public:
  void Once() {
    if (++looks_ < 2000) {
#if defined(__aarch64__)
      __asm__ volatile("yield");
#elif defined(__x86_64__)
      __asm__ volatile("pause");
#endif
    } else {
      std::this_thread::sleep_for(std::chrono::microseconds(20));
    }
  }

 private:
  uint32_t looks_ = 0;
};

// What the game's thread does for the pass, with the game's own code:
//   uint32_t ObjectList(), ObjectCount()    GObjObjects as it is now: guest address of the pointers, how many
//   uint32_t PendingKill(obj)               the virtual at +56
//   void BuildTokens(cls)                   sub_82303830
//   void AddReferences(obj, std::vector<uint32_t>& added)    the virtual at +216
template <class Host>
class GcPass {
 public:
  static constexpr int kMaxWorkers = 4;

  // The game's thread. `unreachable`: what was not reached, in the order of the object list.
  // `wake` is called once the helpers may call Help.
  template <class Wake>
  GcCounts Run(uint8_t* base, const GcGlobals& globals, Host& host, std::vector<uint32_t>& unreachable, Wake&& wake) {
    // A helper of the pass before may still be on its way out.
    for (GcWait wait; inside_.load(std::memory_order_acquire) != 0;) wait.Once();
    base_ = base;
    g_ = globals;
    list_ = host.ObjectList();
    count_ = std::max(int32_t(host.ObjectCount()), int32_t(g_.first));
    blocks_ = (uint32_t(count_) - g_.first + kBlock - 1) / kBlock;
    root_next_ = root_done_ = last_next_ = last_done_ = seen_ = 0;
    joined_ = 1, idle_ = 0;
    pool_.clear(), own_.clear(), later_kill_.clear(), later_tokens_.clear();
    pool_size_ = own_size_ = 0;
    mark_done_ = false;
    counts_ = {};
    if (found_.size() < blocks_) found_.resize(blocks_);
    stage_.store(kRoots, std::memory_order_release);
    wake();

    Worker& me = workers_[0];
    me.Begin(this);
    me.Roots();
    for (GcWait wait; root_done_.load(std::memory_order_acquire) != blocks_;) wait.Once();
    // What only the game's code can answer.
    for (const uint32_t obj : later_kill_) me.Root(obj, host.PendingKill(obj) != 0);
    for (const uint32_t cls : later_tokens_) host.BuildTokens(cls);
    // Making a token stream can make objects.
    for (int32_t i = count_; i < int32_t(host.ObjectCount()); ++i) {
      const uint32_t obj = L32(host.ObjectList() + uint32_t(i) * 4);
      if (!obj) continue;
      seen_.fetch_add(1, std::memory_order_relaxed);
      me.Root(obj, !(L8(obj + kGcFlagRootByte) & kGcFlagRoot) && host.PendingKill(obj) != 0);
      if (me.NeedsTokens(obj)) host.BuildTokens(obj);
      late_.push_back(obj);
    }
    stage_.store(kMarking, std::memory_order_release);
    me.Mark(&host);
    stage_.store(kLast, std::memory_order_release);
    me.Last();
    for (GcWait wait; last_done_.load(std::memory_order_acquire) != blocks_;) wait.Once();
    me.End();
    {
      std::lock_guard lock(mutex_);
      stage_.store(kClosed, std::memory_order_release);
    }
    unreachable.clear();
    for (uint32_t b = 0; b < blocks_; ++b) unreachable.insert(unreachable.end(), found_[b].begin(), found_[b].end());
    for (const uint32_t obj : late_)
      if (L8(obj + kGcFlagLostByte) & kGcFlagLost) unreachable.push_back(obj);
    late_.clear();
    std::lock_guard lock(mutex_);
    counts_.seen = seen_.load(std::memory_order_relaxed);
    return counts_;  // (a helper on its way out may not have added its own yet: only `seen` is exact)
  }

  // How many threads took part in the last pass.
  int Threads() const { return joined_; }

  // A helper thread, `index` from 1. Comes back at once when there is nothing (more) to do.
  void Help(int index) {
    inside_.fetch_add(1, std::memory_order_acq_rel);
    bool join = false;
    {
      std::lock_guard lock(mutex_);
      if (stage_.load(std::memory_order_acquire) != kClosed) {
        join = true;
        ++joined_;
      }
    }
    if (join) {
      Worker& me = workers_[index];
      me.Begin(this);
      me.Roots();
      for (GcWait wait; stage_.load(std::memory_order_acquire) == kRoots;) wait.Once();
      me.Mark(nullptr);
      for (GcWait wait; stage_.load(std::memory_order_acquire) == kMarking;) wait.Once();
      me.Last();
      me.End();
    }
    inside_.fetch_sub(1, std::memory_order_acq_rel);
  }

 private:
  static constexpr uint32_t kBlock = 512;
  enum Stage : int { kRoots, kMarking, kLast, kClosed };

  // Plain loads and stores for the processor; atomic for the compiler, as two workers may meet at an object.
  uint32_t L32(uint32_t a) const {
    return __builtin_bswap32(__atomic_load_n(reinterpret_cast<const uint32_t*>(base_ + a), __ATOMIC_RELAXED));
  }
  uint8_t L8(uint32_t a) const { return __atomic_load_n(base_ + a, __ATOMIC_RELAXED); }
  void S8(uint32_t a, uint8_t v) { __atomic_store_n(base_ + a, v, __ATOMIC_RELAXED); }
  void S32(uint32_t a, uint32_t v) {
    __atomic_store_n(reinterpret_cast<uint32_t*>(base_ + a), __builtin_bswap32(v), __ATOMIC_RELAXED);
  }

  // How an object of one class is followed. The offsets are in the worker's `offsets`, one after the other: the
  // references, those that keep a pending kill (token 2), the arrays, where to prefetch; then the token indices of the
  // parts that need the interpreter.
  struct Plan {
    uint32_t cls, tokens, vtable;
    uint32_t start;
    uint16_t references, keeping, arrays, nested, fetches;
    bool own_code, whole;  // whole: not understood, the interpreter does all of it
  };

  struct Worker {
    GcPass* p = nullptr;
    GcCounts counts;
    std::vector<uint32_t> work, own;

    void Begin(GcPass* pass) {
      p = pass;
      base = pass->base_;
      counts = {};
      work.clear(), own.clear();
      plans.clear(), offsets.clear();
      std::fill(std::begin(table), std::end(table), 0u);
      named_first = named_count = ready_first = ready_count = lists_first = lists_count = refs_first = refs_count = 0;
    }
    void End() {
      std::lock_guard lock(p->mutex_);
      p->counts_.Add(counts);
      counts = {};
    }

    // ---- roots ----

    // 1 pending kill, 0 not, -1: a virtual only the game's code can answer
    int PendingKill(uint32_t obj, int depth = 0) const {
      const uint32_t target = p->L32(p->L32(obj) + 56);
      const bool flag = (p->L8(obj + kGcFlagKillByte) & kGcFlagKill) != 0;
      if (target == p->g_.plain_kill) return flag;
      if (target == p->g_.actor_kill) return flag || (p->L32(obj + 132) & 0x10000000u);
      if (target == p->g_.component_kill) {
        if (flag) return 1;
        const uint32_t owner = p->L32(obj + 68);
        if (!owner) return 0;
        return depth < 8 ? PendingKill(owner, depth + 1) : -1;
      }
      return -1;
    }
    bool NeedsTokens(uint32_t obj) const {
      return p->L32(obj + 52) == p->g_.class_class && !(p->L8(obj + kGcFlagTokensByte) & kGcFlagTokens);
    }
    void Root(uint32_t obj, bool pending_kill) {
      if (pending_kill) p->S8(obj + kGcFlagKillByte, p->L8(obj + kGcFlagKillByte) | kGcFlagKill);
      uint64_t flags;
      std::memcpy(&flags, base + obj + 8, 8);
      flags = __builtin_bswap64(flags);
      const bool root = (flags & (1ull << 14)) != 0;
      const bool kept = ((flags & p->g_.keep) != 0 || p->g_.keep == ~0ull) && !(flags & (1ull << 61));
      if (root || kept)
        work.push_back(obj);
      else
        p->S8(obj + kGcFlagLostByte, p->L8(obj + kGcFlagLostByte) | kGcFlagLost);
    }
    void Roots() {
      std::vector<uint32_t> kill, tokens;
      for (;;) {
        const uint32_t block = p->root_next_.fetch_add(1, std::memory_order_relaxed);
        if (block >= p->blocks_) break;
        const int32_t from = int32_t(p->g_.first + block * kBlock), to = std::min(from + int32_t(kBlock), p->count_);
        uint32_t seen = 0;
        for (int32_t i = from; i < to; ++i) {
          if (i + 12 < p->count_) {
            if (const uint32_t ahead = p->L32(p->list_ + uint32_t(i + 12) * 4)) {
              Fetch(ahead);
              Fetch(ahead + 52);
            }
          }
          const uint32_t obj = p->L32(p->list_ + uint32_t(i) * 4);
          if (!obj) continue;
          ++seen;
          const int answer = (p->L8(obj + kGcFlagRootByte) & kGcFlagRoot) ? 0 : PendingKill(obj);
          if (answer < 0)
            kill.push_back(obj);
          else
            Root(obj, answer != 0);
          if (NeedsTokens(obj)) tokens.push_back(obj);
        }
        if (!kill.empty() || !tokens.empty()) {
          std::lock_guard lock(p->mutex_);
          p->later_kill_.insert(p->later_kill_.end(), kill.begin(), kill.end());
          p->later_tokens_.insert(p->later_tokens_.end(), tokens.begin(), tokens.end());
          kill.clear(), tokens.clear();
        }
        p->seen_.fetch_add(seen, std::memory_order_relaxed);
        p->root_done_.fetch_add(1, std::memory_order_release);
      }
    }

    // ---- the last look ----

    void Last() {
      for (;;) {
        const uint32_t block = p->last_next_.fetch_add(1, std::memory_order_relaxed);
        if (block >= p->blocks_) break;
        std::vector<uint32_t>& found = p->found_[block];
        found.clear();
        const int32_t from = int32_t(p->g_.first + block * kBlock), to = std::min(from + int32_t(kBlock), p->count_);
        for (int32_t i = from; i < to; ++i) {
          if (i + 16 < p->count_) {
            if (const uint32_t ahead = p->L32(p->list_ + uint32_t(i + 16) * 4)) Fetch(ahead + 8);
          }
          const uint32_t obj = p->L32(p->list_ + uint32_t(i) * 4);
          if (obj && (p->L8(obj + kGcFlagLostByte) & kGcFlagLost)) found.push_back(obj);
        }
        p->last_done_.fetch_add(1, std::memory_order_release);
      }
    }

    // ---- marking ----

    void Mark(Host* host) {
      for (;;) {
        if (host && p->own_size_.load(std::memory_order_acquire)) RunOwnCode(*host);
        if (Step()) continue;
        GiveOwnCode();
        if (!TakeOrFinish(host != nullptr)) return;
      }
    }

    // One object further; false when nothing is left here.
    bool Step() {
      if (work.size() > 64 && p->pool_size_.load(std::memory_order_relaxed) == 0) Give();
      while (named_count < kNamed && !work.empty()) {
        const uint32_t obj = work.back();
        work.pop_back();
        Fetch(obj);
        if ((obj & 63) > 8) Fetch(obj + 52);
        named[(named_first + named_count++) % kNamed] = obj;
      }
      while (ready_count < kReady && named_count && (named_count > kNamed / 2 || work.empty())) {
        const uint32_t obj = named[named_first];
        named_first = (named_first + 1) % kNamed;
        --named_count;
        Plan& plan = PlanOf(p->L32(obj + 52));
        const uint16_t* at = offsets.data() + plan.start + plan.references + plan.keeping + plan.arrays + plan.nested;
        for (uint32_t i = 0; i < plan.fetches; ++i) Fetch(obj + at[i]);
        ready[(ready_first + ready_count++) % kReady] = {obj, uint32_t(&plan - plans.data())};
      }
      if (ready_count) {
        const Ready r = ready[ready_first];
        ready_first = (ready_first + 1) % kReady;
        --ready_count;
        Follow(r.obj, plans[r.plan]);
        return true;
      }
      if (lists_count) {
        ReadOldestList();
        return true;
      }
      if (refs_count) {
        while (refs_count) LookAtOldest();
        return true;
      }
      return !work.empty();
    }

    void Follow(uint32_t obj, Plan& plan) {
      ++counts.followed;
      const uint32_t vtable = p->L32(obj);
      if (vtable != plan.vtable) {
        plan.vtable = vtable;
        plan.own_code = p->L32(vtable + 216) != p->g_.no_references;
      }
      if (plan.own_code) {
        own.push_back(obj);
        if (own.size() >= 16) GiveOwnCode();
      }
      if (plan.whole) {
        Interpret(obj, plan.tokens, 0, true);
        return;
      }
      const uint16_t* at = offsets.data() + plan.start;
      for (uint32_t i = 0; i < plan.references; ++i) Read(obj + *at++, 1);
      for (uint32_t i = 0; i < plan.keeping; ++i) Read(obj + *at++, 2);
      for (uint32_t i = 0; i < plan.arrays; ++i) ReadArray(obj + *at++);
      for (uint32_t i = 0; i < plan.nested; ++i) Interpret(obj, plan.tokens, *at++, false);
    }

    void ReadArray(uint32_t where) {
      const uint32_t list = p->L32(where);
      const int32_t count = int32_t(p->L32(where + 4));
      if (count <= 0) return;
      Fetch(list);
      if (lists_count == kLists) ReadOldestList();
      lists[(lists_first + lists_count++) % kLists] = {list, count};
    }
    void ReadOldestList() {
      const List l = lists[lists_first];
      lists_first = (lists_first + 1) % kLists;
      --lists_count;
      for (int32_t j = 0; j < l.count; ++j) {
        if (!(j & 15)) Fetch(l.at + uint32_t(j) * 4 + 128);
        Read(l.at + uint32_t(j) * 4, 3);
      }
    }

    void Read(uint32_t slot, uint32_t kind) {
      const uint32_t obj = p->L32(slot);
      if (!obj || (obj >= p->g_.permanent_low && obj <= p->g_.permanent_high)) return;
      Fetch(obj + 8);
      if (refs_count == kRefs) LookAtOldest();
      refs[(refs_first + refs_count++) % kRefs] = {slot, obj, kind};
    }
    void LookAtOldest() {
      const Reference r = refs[refs_first];
      refs_first = (refs_first + 1) % kRefs;
      --refs_count;
      ++counts.references;
      if (r.kind != 2 && (p->L8(r.obj + kGcFlagKillByte) & kGcFlagKill)) {
        p->S32(r.slot, 0);
        if (r.kind == 7) {  // a delegate: the function's name goes with the object
          p->S32(r.slot + 4, 0);
          p->S32(r.slot + 8, 0);
        }
        ++counts.cleared;
        return;
      }
      const uint8_t lost = p->L8(r.obj + kGcFlagLostByte);
      if (lost & kGcFlagLost) {
        p->S8(r.obj + kGcFlagLostByte, uint8_t(lost & ~kGcFlagLost));
        work.push_back(r.obj);
      }
    }

    // The game's loop over a token stream: all of it, or one nested part of it (from its token to back at the top).
    void Interpret(uint32_t obj, uint32_t tokens, uint32_t at, bool all) {
      Level* level = levels;
      *level = {obj, 0, -1, ~0u};
      uint32_t data = obj, returns = 0;
      for (bool begun = false;; begun = true) {
        for (uint32_t k = 0; k < returns; ++k) {
          if (--level->left > 0) {
            data = level->data += level->stride;
            at = level->start;
            break;
          }
          --level;
          data = level->data;
        }
        if (!all && begun && level == levels) return;
        const uint32_t token = p->L32(tokens + at++ * 4);
        const uint32_t type = (token >> 16) & 0xFF, where = data + (token & 0xFFFF);
        switch (type) {
          case 1:
          case 2:
          case 7:
            returns = token >> 24;
            Read(where, type);
            break;
          case 3:
            returns = token >> 24;
            ReadArray(where);
            break;
          case 4: {
            const uint32_t stride = p->L32(tokens + at * 4), skip = p->L32(tokens + (at + 1) * 4);
            const int32_t count = int32_t(p->L32(where + 4));
            ++level;
            *level = {p->L32(where), stride, count, at + 2};
            data = level->data;
            if (count != 0) {
              Fetch(data);
              Fetch(data + 64);
              at += 2;
              returns = 0;
            } else {
              const uint32_t to = (skip + at + 1) & 0xFFFFFF;
              returns = (p->L32(tokens + (to - 1) * 4) >> 24) - (skip >> 24);
              at = to;
            }
            break;
          }
          case 5:
            ++level;
            *level = {data, p->L32(tokens + at * 4), int32_t(p->L32(tokens + (at + 1) * 4)), at + 2};
            at += 2;
            returns = 0;
            break;
          case 6:
            return;
          default:
            break;  // as in the game: the number of levels to leave stays what it was
        }
      }
    }

    // ---- plans ----

    Plan& PlanOf(uint32_t cls) {
      uint32_t h = ((cls >> 4) * 0x9E3779B1u) >> 19;  // 8192 places
      for (;; h = (h + 1) & (kTable - 1)) {
        const uint32_t i = table[h];
        if (!i) break;
        if (plans[i - 1].cls == cls) return plans[i - 1];
      }
      // Never full: the last quarter's classes share one plan that is made again each time.
      if (plans.size() < kTable * 3 / 4) {
        plans.push_back(MakePlan(cls));
        table[h] = uint32_t(plans.size());
        return plans.back();
      }
      plans.push_back(MakePlan(cls));
      return plans.back();
    }

    Plan MakePlan(uint32_t cls) {
      const uint32_t tokens = p->L32(cls + 352);
      Plan plan{cls, tokens, 0, uint32_t(offsets.size()), 0, 0, 0, 0, 0, false, false};
      one.clear(), two.clear(), three.clear(), parts.clear();
      uint32_t at = 0;
      bool good = true;
      while (good) {
        const uint32_t token = p->L32(tokens + at * 4), type = (token >> 16) & 0xFF;
        const uint16_t offset = uint16_t(token);
        if (type == 6) break;
        if (at > 4000) good = false;
        if (type == 4 || type == 5) {
          parts.push_back(uint16_t(at));
          at += 3;
          for (int32_t depth = 1; depth > 0 && good;) {
            const uint32_t inner = p->L32(tokens + at * 4), t = (inner >> 16) & 0xFF;
            if (t == 4 || t == 5) {
              ++depth;
              at += 3;
            } else if (t == 1 || t == 2 || t == 3 || t == 7) {
              depth -= int32_t(inner >> 24);
              ++at;
              if (depth < 0) good = false;
            } else {
              good = false;
            }
            if (at > 4000) good = false;
          }
          continue;
        }
        if (token >> 24) good = false;
        if (type == 1)
          one.push_back(offset);
        else if (type == 2)
          two.push_back(offset);
        else if (type == 3)
          three.push_back(offset);
        else if (type == 7)
          parts.push_back(uint16_t(at));
        else
          good = false;
        ++at;
      }
      if (!good) {
        plan.whole = true;
        return plan;
      }
      const auto put = [&](const std::vector<uint16_t>& v) {
        offsets.insert(offsets.end(), v.begin(), v.end());
        return uint16_t(v.size());
      };
      plan.references = put(one);
      plan.keeping = put(two);
      plan.arrays = put(three);
      plan.nested = put(parts);
      one.insert(one.end(), two.begin(), two.end());
      one.insert(one.end(), three.begin(), three.end());
      std::sort(one.begin(), one.end());
      int32_t line = -64;
      for (const uint16_t o : one) {
        if (int32_t(o) - line < 48 || plan.fetches == 16) continue;
        line = o;
        offsets.push_back(o);
        ++plan.fetches;
      }
      return plan;
    }

    // ---- sharing ----

    void Give() {
      const size_t half = work.size() / 2;
      std::lock_guard lock(p->mutex_);
      p->pool_.insert(p->pool_.end(), work.begin(), work.begin() + half);
      p->pool_size_.store(uint32_t(p->pool_.size()), std::memory_order_release);
      work.erase(work.begin(), work.begin() + half);
    }
    void GiveOwnCode() {
      if (own.empty()) return;
      std::lock_guard lock(p->mutex_);
      p->own_.insert(p->own_.end(), own.begin(), own.end());
      p->own_size_.store(uint32_t(p->own_.size()), std::memory_order_release);
      own.clear();
    }
    void RunOwnCode(Host& host) {
      // Kept, like every list here: a new one each time was ~170 trips to the memory allocator a pass, whose lock the
      // helpers and the renderer hold too: 3 ms of a pass of 17 on the Citadel (run 26).
      std::vector<uint32_t>& now = p->own_now_;
      now.clear();
      {
        std::lock_guard lock(p->mutex_);
        now.swap(p->own_);
        p->own_size_.store(0, std::memory_order_release);
      }
      for (const uint32_t obj : now) {
        ++counts.own_code;
        host.AddReferences(obj, work);
        if (work.size() > 64 && p->pool_size_.load(std::memory_order_relaxed) == 0) Give();
      }
    }
    // False: everyone has run out, the marking is over.
    bool TakeOrFinish(bool game_thread) {
      std::unique_lock lock(p->mutex_);
      for (;;) {
        if (p->mark_done_.load(std::memory_order_relaxed)) return false;
        if (!p->pool_.empty()) {
          const size_t n = std::min<size_t>(std::max<size_t>(p->pool_.size() / 2, 16), p->pool_.size());
          work.insert(work.end(), p->pool_.end() - n, p->pool_.end());
          p->pool_.resize(p->pool_.size() - n);
          p->pool_size_.store(uint32_t(p->pool_.size()), std::memory_order_release);
          return true;
        }
        if (game_thread && !p->own_.empty()) return true;
        if (++p->idle_ == p->joined_ && p->own_.empty()) {
          p->mark_done_.store(true, std::memory_order_release);
          return false;
        }
        lock.unlock();
        for (GcWait wait; !p->mark_done_.load(std::memory_order_acquire) && !p->pool_size_.load(std::memory_order_acquire) &&
                          !(game_thread && p->own_size_.load(std::memory_order_acquire));)
          wait.Once();
        lock.lock();
        --p->idle_;
      }
    }

    void Fetch(uint32_t a) const { __builtin_prefetch(base + a, 0, 3); }

    static constexpr uint32_t kNamed = 8, kReady = 6, kLists = 6, kRefs = 16, kTable = 8192;
    struct Ready {
      uint32_t obj, plan;
    };
    struct List {
      uint32_t at;
      int32_t count;
    };
    struct Reference {
      uint32_t slot, obj, kind;  // kind: the token's type (3 = an array's element)
    };
    struct Level {
      uint32_t data, stride;
      int32_t left;
      uint32_t start;
    };
    uint8_t* base = nullptr;
    std::vector<Plan> plans;
    std::vector<uint16_t> offsets, one, two, three, parts;
    uint32_t table[kTable] = {};
    uint32_t named[kNamed];
    Ready ready[kReady];
    List lists[kLists];
    Reference refs[kRefs];
    uint32_t named_first = 0, named_count = 0, ready_first = 0, ready_count = 0;
    uint32_t lists_first = 0, lists_count = 0, refs_first = 0, refs_count = 0;
    Level levels[132];
  };

  uint8_t* base_ = nullptr;
  GcGlobals g_;
  uint32_t list_ = 0;
  int32_t count_ = 0;
  uint32_t blocks_ = 0;
  std::atomic<int> stage_{kClosed};
  std::atomic<int> inside_{0};
  alignas(64) std::atomic<uint32_t> root_next_{0};
  alignas(64) std::atomic<uint32_t> root_done_{0};
  alignas(64) std::atomic<uint32_t> last_next_{0};
  alignas(64) std::atomic<uint32_t> last_done_{0};
  alignas(64) std::atomic<uint32_t> pool_size_{0};
  alignas(64) std::atomic<uint32_t> own_size_{0};
  std::atomic<uint32_t> seen_{0};
  std::atomic<bool> mark_done_{false};
  // Under the mutex:
  alignas(64) std::mutex mutex_;
  int joined_ = 0, idle_ = 0;
  std::vector<uint32_t> pool_, own_, later_kill_, later_tokens_;
  GcCounts counts_;
  // The game's thread's, and one block's finder's:
  std::vector<uint32_t> late_, own_now_;
  std::vector<std::vector<uint32_t>> found_;
  Worker workers_[kMaxWorkers];
};

}  // namespace me2nx
