#if defined(ESP_PLATFORM)

#include "hc595.h"

#include <Arduino.h>

namespace mplc {

bool Hc595Driver::begin() {
    pinMode(data_, OUTPUT);
    pinMode(clock_, OUTPUT);
    pinMode(latch_, OUTPUT);
    digitalWrite(clock_, LOW);
    digitalWrite(latch_, LOW);
    shift();
    return true;
}

size_t Hc595Driver::scan(FoundDevice* out, size_t max) {
    size_t n = 0;
    for (; n < chips_ * 8u && n < max; ++n) out[n] = {n, 0, false};
    return n;
}

BindError Hc595Driver::attach(uint64_t address, Role) {
    return address < chips_ * 8u ? BindError::Ok : BindError::BadAddress;
}

bool Hc595Driver::write(uint64_t address, float value) {
    const uint32_t mask = 1ul << address;
    bits_ = value != 0 ? bits_ | mask : bits_ & ~mask;
    shift();
    return true;
}

void Hc595Driver::shift() {
    for (int chip = chips_ - 1; chip >= 0; --chip) {
        shiftOut(data_, clock_, MSBFIRST, static_cast<uint8_t>(bits_ >> (8 * chip)));
    }
    digitalWrite(latch_, HIGH);
    digitalWrite(latch_, LOW);
}

}  // namespace mplc

#endif
