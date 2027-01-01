// ME2-NX (2027-01-01): what the GPU last found about the objects Umbra asks for, for when its answer is late.
//
// Mass Effect 2 finds what is hidden with Umbra, and Umbra draws from it: it goes through the scene from the front, asks
// the GPU about boxes and wants the answers in the same frame. Up to ten objects it takes for hidden share one question; if
// that is answered "visible" it asks for each of them alone, and those questions come when the drawing thread has nothing
// else to do. On the console the GPU is a moment behind. Here it is most of a frame behind, so the first round of questions
// is answered in time (128 a frame in the Illusive Man's room, run 4) and the later ones are not (46 a frame). Those were
// answered "visible": 97 of 100 objects were not, each group had ten more questions, and what is behind walls was drawn.
//
// An object is taken as still hidden when the GPU found it hidden kSteady times in a row, the last time not more than
// kRecent frames ago, and the camera has not jumped. The question was asked all the same, and its answer is looked at in the
// next frame: what comes into view appears a frame late at most, or two if that answer is late as well.
//
// One thread asks (UE3's rendering thread): no locks.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace me2nx {

class UmbraHistory {
 public:
  static constexpr uint16_t kSteady = 8;
  static constexpr uint64_t kRecent = 3;

  // In all of them, 'ask(seq)' is the GPU's answer to an earlier question: 1 visible, 0 hidden, -1 not there.

  // Whether the object can be taken as hidden in 'frame'.
  template <class Ask>
  bool Hidden(uint32_t object, uint64_t frame, Ask&& ask) {
    Entry* e = Find(object);
    if (!e) return false;
    CatchUp(*e, frame, ask);
    return e->hidden >= kSteady && e->place == place_ && frame - e->frame <= kRecent;
  }

  // The GPU's answer to a question of 'frame'.
  template <class Ask>
  void Answered(uint32_t object, uint64_t frame, bool visible, Ask&& ask) {
    Entry& e = FindOrMake(object);
    CatchUp(e, frame, ask);
    Set(e, frame, visible, place_);
  }

  // The answer to 'seq', asked for in 'frame', is late; it is looked at the next time.
  void Late(uint32_t object, uint64_t frame, uint64_t seq) {
    Entry& e = FindOrMake(object);
    if (e.late[1].seq == seq) return;
    e.late[0] = e.late[1];
    e.late[1] = {seq, frame, place_};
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

  struct Entry {
    uint32_t object = 0;      // 0: free
    uint32_t place = 0;       // of the camera, 'hidden' was counted from
    uint64_t frame = 0;       // of the newest answer
    struct Question {
      uint64_t seq = 0, frame = 0;
      uint32_t place = 0;
    } late[2];                // without an answer yet, the newer one last
    uint16_t hidden = 0;      // answers "hidden" in a row
    bool visible = false;     // an answer of 'frame' was "visible"
  };
  static constexpr size_t kSets = 2048, kWays = 4;

  template <class Ask>
  static void CatchUp(Entry& e, uint64_t frame, Ask&& ask) {
    for (Entry::Question& q : e.late) {
      if (!q.seq || q.frame == frame) continue;
      const int answer = ask(q.seq);
      if (answer < 0 && frame - q.frame <= kRecent) continue;
      if (answer < 0) e.hidden = 0;  // never came
      else if (q.frame >= e.frame) Set(e, q.frame, answer != 0, q.place);
      q.seq = 0;
    }
  }
  static void Set(Entry& e, uint64_t frame, bool visible, uint32_t place) {
    if (e.place != place || frame - e.frame > kRecent) e.hidden = 0;
    if (e.frame == frame && e.visible) visible = true;  // asked for twice: seen once is seen
    else if (e.frame == frame && !visible && e.hidden) return;
    e.place = place;
    e.frame = frame;
    e.visible = visible;
    e.hidden = visible ? 0 : e.hidden < UINT16_MAX ? uint16_t(e.hidden + 1) : e.hidden;
  }

  Entry* SetOf(uint32_t object) { return &entries_[((object * 2654435761u) >> (32 - 11)) * kWays]; }
  Entry* Find(uint32_t object) {
    Entry* const set = SetOf(object);
    for (size_t i = 0; i < kWays; ++i)
      if (set[i].object == object) return &set[i];
    return nullptr;
  }
  Entry& FindOrMake(uint32_t object) {
    if (Entry* e = Find(object)) return *e;
    Entry* const set = SetOf(object);
    Entry* oldest = set;
    for (size_t i = 1; i < kWays; ++i)
      if (set[i].frame < oldest->frame) oldest = &set[i];
    *oldest = {};
    oldest->object = object;
    return *oldest;
  }

  std::array<Entry, kSets * kWays> entries_{};
  struct View {
    uint32_t state = 0, place = 0;
    uint64_t used = 0;
    float eye[3] = {}, forward[3] = {};
  };
  std::array<View, 4> views_{};
  uint64_t uses_ = 0;
  uint32_t places_ = 0;
  uint32_t place_ = 0;  // the camera's now; another view's objects are other ones as well
};

}  // namespace me2nx
