#pragma once
#include <stddef.h>
#include <stdint.h>

namespace pip {
// The same bounded streaming implementation is built on the Mac and ESP32.
struct IO {
  virtual size_t read(uint8_t *data, size_t length) = 0;
  virtual size_t write(const uint8_t *data, size_t length) = 0;
  virtual bool seek(uint32_t offset) = 0;
  virtual ~IO() = default;
};
using Yield = void (*)();
bool encode(IO &wav, IO &ogg, uint32_t serial, Yield tick = nullptr);
bool decode(IO &ogg, IO &wav, Yield tick = nullptr);
}
