// ME2-NX (2027-01-01): the GPU's answers to Umbra's questions, which come a frame late here.
//
// Mass Effect 2 finds what is hidden with Umbra, and Umbra draws from it: it goes through the scene from the front, asks
// the GPU about boxes and wants the answers in the same frame. What was hidden it asks about in every frame (up to ten
// objects share one question; if that is answered "visible", it asks for each of them alone). What was visible it draws at
// once and asks about a ninth of it a frame, the longest not asked first. On the console the GPU is a moment behind. Here it
// is most of a frame behind: every one of the questions was late and answered "visible", so each object was visible to Umbra
// for ever and what is behind walls was drawn (run 7: 41 questions a frame in the Illusive Man's room, none answered in time).
//
// So the answers are kept, and a frame later, before Umbra goes through the scene again, they are written into what Umbra
// remembers about its objects (me2nx_occlusion.cpp):
//   hidden    Umbra then asks about the object in every frame. Until the GPU found it hidden kSteady times in a row the
//             late answer is "visible" and it is drawn; from then on the late answer is "hidden".
//   visible   Umbra draws it at once in this frame: what comes into view is one frame late, two if the answer is later still.
//   a group   that is visible: Umbra asks for each of its objects alone in this frame, and they are drawn in it.
// An object is taken as hidden only when its last answer is not older than kRecent frames and the camera has not jumped.
//
// One thread asks (UE3's rendering thread): no locks.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace me2nx {

class UmbraHistory {
 public:
  static constexpr uint16_t kSteady = 3;
  static constexpr uint64_t kRecent = 3;
  static constexpr uint32_t kGroup = 10;

  struct Object {
    uint32_t id = 0;      // the same for the object in every frame, never 0
    uint32_t number = 0;  // what Umbra calls it in this frame
    bool node = false;    // a place of Umbra's tree, with all that is in it
  };
  struct Question {
    Object object[kGroup];
    uint32_t count = 0;
    uint32_t camera = 0;  // whose memory the answer belongs to
    uint32_t place = 0;
    uint64_t seq = 0, frame = 0;
  };
  // What Umbra is to remember about an object.
  enum class Now { kVisible, kHidden, kSteadyHidden, kAlone };

  // Whether the object can be taken as hidden in 'frame'.
  bool Hidden(uint32_t id, uint64_t frame) {
    const Entry* e = Find(id);
    return e && e->hidden >= kSteady && e->place == place_ && frame - e->frame <= kRecent;
  }

  // The GPU's answer to 'seq', asked for in 'frame', that was there in time. Umbra has it already.
  void Answered(const Question& q, uint64_t frame, uint64_t seq, bool visible) {
    if (!late_.empty() && late_.back().seq == seq) late_.pop_back();  // it was not when Umbra looked first
    if (visible && q.count > 1) return;  // Umbra asks for each of them alone now
    for (uint32_t i = 0; i < q.count; ++i) Set(FindOrMake(q.object[i].id), frame, visible, place_);
  }

  // The answer to 'seq', asked for in 'frame', is late; it is looked at in the next frames.
  void Late(const Question& q, uint64_t frame, uint64_t seq) {
    if (!q.count || (!late_.empty() && late_.back().seq == seq) || late_.size() >= kMostLate) return;
    late_.push_back(q);
    late_.back().seq = seq;
    late_.back().frame = frame;
    late_.back().place = place_;
  }

  // Before Umbra goes through the scene for 'camera' in 'frame': the late answers that have come since. 'ask(seq)': 1 visible,
  // 0 hidden, -1 not there. 'tell(object, now)': for Umbra's memory.
  template <class Ask, class Tell>
  void Resolve(uint32_t camera, uint64_t frame, Ask&& ask, Tell&& tell) {
    size_t kept = 0;
    for (size_t i = 0; i < late_.size(); ++i) {
      const Question& q = late_[i];
      const bool old = frame - q.frame > kRecent;
      const int answer = q.frame == frame || (q.camera != camera && !old) ? -1 : ask(q.seq);
      if (answer < 0) {
        if (!old) {
          if (kept != i) late_[kept] = q;
          ++kept;
        }
        continue;
      }
      if (q.camera != camera) continue;
      for (uint32_t k = 0; k < q.count; ++k) {
        Entry& e = FindOrMake(q.object[k].id);
        if (q.frame < e.frame) continue;  // a newer answer was there first
        if (answer && q.count > 1) {
          Doubt(e, q.frame);
          tell(q.object[k], Now::kAlone);
          continue;
        }
        Set(e, q.frame, answer != 0, q.place);
        tell(q.object[k], e.visible ? Now::kVisible : e.hidden >= kSteady && e.place == place_ ? Now::kSteadyHidden : Now::kHidden);
      }
    }
    late_.resize(kept);
  }

  // Before the objects of a view ('state': which view it is): where the picture is taken from, and the direction (length 1).
  // A jump (the next shot of a cutscene, a loaded place) makes what was hidden from the old place unknown. True when it was one.
  bool Camera(uint32_t state, const float* eye, const float* forward) {
    View* v = &views_[0];
    for (View& one : views_) {
      if (one.state == state) { v = &one; break; }
      if (one.used < v->used) v = &one;
    }
    const float dx = eye[0] - v->eye[0], dy = eye[1] - v->eye[1], dz = eye[2] - v->eye[2];
    const float turn = forward[0] * v->forward[0] + forward[1] * v->forward[1] + forward[2] * v->forward[2];
    const bool still = v->state == state && v->place && dx * dx + dy * dy + dz * dz < kJump * kJump && turn > kTurn;  // a NaN: no
    for (int i = 0; i < 3; ++i) v->eye[i] = eye[i], v->forward[i] = forward[i];
    v->state = state;
    v->used = ++uses_;
    if (!still) v->place = ++places_;
    place_ = v->place;
    return !still;
  }

 private:
  static constexpr float kJump = 300.0f;  // units (3 m) a frame: 90 m/s
  static constexpr float kTurn = 0.92f;   // 23 degrees a frame: 690 a second
  static constexpr size_t kMostLate = 4096;

  struct Entry {
    uint32_t id = 0;          // 0: free
    uint32_t place = 0;       // of the camera, 'hidden' was counted from
    uint64_t frame = 0;       // of the newest answer
    uint16_t hidden = 0;      // answers "hidden" in a row
    uint16_t before = 0;      // ... before a group it was in was visible: which of them it was is not known yet
    bool visible = false;     // the answer of 'frame' was "visible"
  };
  static constexpr size_t kSets = 2048, kWays = 4;

  static void Set(Entry& e, uint64_t frame, bool visible, uint32_t place) {
    if (e.place != place || frame - e.frame > kRecent) e.hidden = e.before = 0;
    if (e.frame == frame && e.visible) visible = true;  // asked for twice: seen once is seen
    else if (e.frame == frame && !visible && e.hidden) return;
    e.place = place;
    e.frame = frame;
    e.visible = visible;
    if (visible) e.hidden = 0;
    else if (e.before) e.hidden = e.before;  // it was another one of the group
    else if (e.hidden < UINT16_MAX) ++e.hidden;
    e.before = 0;
  }
  static void Doubt(Entry& e, uint64_t frame) {
    if (e.hidden) e.before = e.hidden;
    e.hidden = 0;
    e.visible = false;
    e.frame = frame;
  }

  Entry* SetOf(uint32_t id) { return &entries_[((id * 2654435761u) >> (32 - 11)) * kWays]; }
  Entry* Find(uint32_t id) {
    Entry* const set = SetOf(id);
    for (size_t i = 0; i < kWays; ++i)
      if (set[i].id == id) return &set[i];
    return nullptr;
  }
  Entry& FindOrMake(uint32_t id) {
    if (Entry* e = Find(id)) return *e;
    Entry* const set = SetOf(id);
    Entry* oldest = set;
    for (size_t i = 1; i < kWays; ++i)
      if (set[i].frame < oldest->frame) oldest = &set[i];
    *oldest = {};
    oldest->id = id;
    return *oldest;
  }

  std::array<Entry, kSets * kWays> entries_{};
  std::vector<Question> late_;  // in the order they were asked
  struct View {
    uint32_t state = 0, place = 0;
    uint64_t used = 0;
    float eye[3] = {}, forward[3] = {};
  };
  std::array<View, 4> views_{};
  uint64_t uses_ = 0;
  uint32_t places_ = 0;
  uint32_t place_ = 0;  // the camera's now
};

// What Umbra remembers about its objects for one camera, written the way Umbra does (sub_82DE1DD0 for an object, sub_82DE1748
// and sub_82DE1800 for a place of its tree). The camera: +764 how many objects, +768 eight bytes for each (+0 how often in a row
// it was hidden, +1 visible), +776 how many places, +780 twelve bytes for each (+8: in 0x3FC00000 how often hidden), +792 a bit for
// each, set when it was visible. 'parents': 24 bytes a place, +12 the one it is in, times four.
struct UmbraMemory {
  uint8_t* base;
  uint32_t camera;
  uint32_t parents;

  uint32_t Load(uint32_t at) const { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + at)); }
  void Store(uint32_t at, uint32_t value) const { *reinterpret_cast<uint32_t*>(base + at) = __builtin_bswap32(value); }

  bool Write(const UmbraHistory::Object& o, UmbraHistory::Now now) const {
    using Now = UmbraHistory::Now;
    if (!o.node) {
      const uint32_t table = Load(camera + 768);
      if (!table || o.number >= Load(camera + 764)) return false;
      uint8_t* const e = base + table + o.number * 8;
      if (now == Now::kVisible) {
        e[0] = 0;
        if (!e[1]) e[1] = 1;
      } else {
        // Hidden more than once in a row: it may share a question.
        e[0] = now == Now::kSteadyHidden ? (e[0] > 2 ? e[0] : 2) : 1;
        e[1] = 0;
      }
      return true;
    }
    const uint32_t count = Load(camera + 776), table = Load(camera + 780), bits = Load(camera + 792);
    if (!table || !bits || o.number >= count) return false;
    const uint32_t entry = table + o.number * 12 + 8, kept = Load(entry);
    uint32_t times = (kept >> 22) & 0xFF;
    if (now == Now::kSteadyHidden) times = times ? times : 1;  // once is enough for a place to share a question
    else times = 0;
    Store(entry, (kept & ~(0xFFu << 22)) | (times << 22));
    if (now != Now::kVisible) {
      const uint32_t word = bits + (o.number >> 5) * 4;
      Store(word, Load(word) & ~(1u << (o.number & 31)));
      return true;
    }
    uint32_t at = o.number;
    for (int depth = 0; depth < 256 && at < count; ++depth) {  // and every place it is in
      const uint32_t word = bits + (at >> 5) * 4, bit = 1u << (at & 31);
      if (Load(word) & bit) break;
      Store(word, Load(word) | bit);
      at = uint32_t(int32_t(Load(parents + at * 24 + 12)) >> 2);
    }
    return true;
  }
};

}  // namespace me2nx
