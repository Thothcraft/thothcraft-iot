#pragma once
#include <atomic>
#include <cstdint>

namespace Pinetime::Controllers::CompanionStyle {
  // One atomic snapshot. Never call LVGL on the BLE thread or write flash per preview.
  // RGB565, layout and six favorite bits. The phone restores preferences on reconnect.
  inline std::atomic<uint32_t> value {0x867f};
  inline bool Apply(const uint8_t* bytes, unsigned length) {
    if (length != 5 || bytes[0] != 1 || bytes[1] > 2 || bytes[4] > 63) return false;
    value.store(uint32_t(bytes[2]) | (uint32_t(bytes[3]) << 8) |
                (uint32_t(bytes[1]) << 16) | (uint32_t(bytes[4]) << 24));
    return true;
  }
  constexpr uint32_t Color(uint32_t style) {
    return ((style & 0xf800) << 8) | ((style & 0x7e0) << 5) | ((style & 31) << 3);
  }
}
