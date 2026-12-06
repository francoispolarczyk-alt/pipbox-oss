#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace pip {
enum class ButtonAction : uint8_t { None, Tap, Hold, Release };
struct ButtonEvent {
  ButtonAction action = ButtonAction::None;
  uint32_t pressId = 0;
};
// Sampled by the input task, never by a potentially blocking network loop.
class ButtonInput {
 public:
  ButtonEvent sample(bool down, uint32_t now) {
    if (down != raw_) { raw_ = down; changed_ = now; }
    if (raw_ != stable_ && uint32_t(now - changed_) >= 30) {
      stable_ = raw_;
      if (stable_) { pressed_ = now; ++id_; held_ = false; }
      else return {held_ ? ButtonAction::Release : ButtonAction::Tap, id_};
    }
    if (stable_ && !held_ && uint32_t(now - pressed_) >= 450) {
      held_ = true;
      return {ButtonAction::Hold, id_};
    }
    return {};
  }
  bool down() const { return stable_; }
  bool held() const { return stable_ && held_; }
  uint32_t pressId() const { return id_; }
 private:
  bool raw_ = false, stable_ = false, held_ = false;
  uint32_t changed_ = 0, pressed_ = 0, id_ = 0;
};
class UnreadBlink {
 public:
  bool sample(bool unread, uint32_t now, bool playing = false) {
    const uint8_t mode = playing ? 2 : unread ? 1 : 0;
    if (mode != previous_) start_ = now;
    previous_ = mode;
    return mode && (uint32_t(now - start_) / (playing ? 100 : 400)) % 2 == 0;
  }
 private:
  uint8_t previous_ = 0;
  uint32_t start_ = 0;
};
inline uint16_t read16(const uint8_t *p) { return p[0] | (uint16_t(p[1]) << 8); }
inline uint32_t read32(const uint8_t *p) { return read16(p) | (uint32_t(read16(p+2)) << 16); }
// Only the bounded mono PCM format written by our decoder is playable.
inline bool validWav(const uint8_t *h, uint32_t size) {
  if (size < 46 || size > 960044) return false;
  return !memcmp(h,"RIFF",4) && !memcmp(h+8,"WAVEfmt ",8) &&
    read32(h+4) == size-8 && read32(h+16) == 16 &&
    read16(h+20) == 1 && read16(h+22) == 1 && read32(h+24) == 16000 &&
    read32(h+28) == 32000 && read16(h+32) == 2 && read16(h+34) == 16 &&
    !memcmp(h+36,"data",4) && read32(h+40) == size-44 && !(size % 2);
}
}  // namespace pip
