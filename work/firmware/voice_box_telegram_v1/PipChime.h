#pragma once
#include <stdint.h>
#include <math.h>
namespace pip {
enum class Chime { Playback, Arrival };
constexpr uint32_t CHIME_RATE = 16000;
inline uint32_t chimeSamples(Chime kind) {
  return kind == Chime::Arrival ? 40000 : 8000; // 2.5 s arrival melody / 500 ms playback cue
}
inline int16_t chimeSample(Chime kind, uint32_t index) {
  if (index >= chimeSamples(kind)) return 0;
  float hz;
  uint32_t position, sounding;
  if (kind == Chime::Arrival) {
    // Original lilting C-major phrase; a longer final note settles gently.
    const float notes[] = {523.251f, 659.255f, 783.991f, 1046.502f,
                           880.0f, 783.991f, 659.255f, 523.251f};
    const uint32_t lengths[] = {4000, 4000, 6000, 4000, 4000, 4000, 4000, 10000};
    uint32_t note = 0;
    position = index;
    while (note < 7 && position >= lengths[note]) position -= lengths[note++];
    sounding = lengths[note] - 640;
    hz = notes[note];
  } else {
    const float notes[] = {783.991f, 1046.502f};
    hz = notes[index / 4000];
    position = index % 4000;
    sounding = 3200;
  }
  if (position >= sounding) return 0;
  const float phase = 6.28318530718f * hz * float(position) / CHIME_RATE;
  // Rounded attack/release and low amplitude prevent abrupt clicks.
  const float envelope = sinf(3.14159265359f * float(position) / float(sounding - 1));
  return int16_t(4800.f * envelope * envelope * (sinf(phase) + .15f * sinf(2 * phase)));
}
}
