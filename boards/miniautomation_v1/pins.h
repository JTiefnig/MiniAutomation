// MiniAutomation board v1 (ESP32 DevKit): which GPIO is wired to what.
#pragma once

#include <cstdint>

namespace pins {
constexpr uint8_t kShiftData = 19;
constexpr uint8_t kShiftClock = 15;
constexpr uint8_t kShiftLatch = 5;
constexpr uint8_t kShiftChips = 2;
constexpr uint8_t kOneWire = 4;
constexpr uint8_t kSda = 21;
constexpr uint8_t kScl = 22;
constexpr uint8_t kBootButton = 0;
constexpr uint8_t kSerialTx = 1;
constexpr uint8_t kSerialRx = 3;
}  // namespace pins
