/**
 * @file        audio/downmix.cpp
 * @brief       Output-stage mix parameters: 5.1 fold, 5.1 matrix and master gain
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */
#include <mutex>

#include <rex/audio/downmix.h>
#include <rex/cvar.h>

// DAO-NX (2026-12-29): the user: "audio boost, is this possible to boost the audio? It can be a little quiet in
// handheld". Read by the Switch output (audio/switch/switch_audio_system.cpp, BoostLimiter) for every buffer, so the
// options menu (L+R+Minus) changes it while the game runs.
REXCVAR_DEFINE_DOUBLE(audio_boost_db, 0.0, "Audio",
                      "Switch output: the whole mix louder by this many dB (0 to 12; the options menu offers 0, 6 "
                      "and 10), with a limiter that turns the loudest moments down instead of letting them clip");

namespace rex::audio {
namespace {

// One output device exists, so the mix parameters are process state. The
// reader is the SDL device callback, which runs every 5.33 ms, so a plain
// mutex costs nothing and avoids a torn read across the four weights.
std::mutex g_mutex;
StereoFold g_fold = {};
SurroundMix g_mix = {};
float g_gain = 1.0f;

}  // namespace

void SetStereoFold(const StereoFold& fold) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_fold = fold;
}

StereoFold GetStereoFold() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_fold;
}

void SetSurroundMix(const SurroundMix& mix) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_mix = mix;
}

SurroundMix GetSurroundMix() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_mix;
}

void SetOutputGain(float linear) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_gain = linear;
}

float GetOutputGain() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_gain;
}

}  // namespace rex::audio
