#if defined(ESP_PLATFORM)

#include "gpio.h"

#include <Arduino.h>

namespace mplc {

size_t GpioDriver::scan(FoundDevice* out, size_t max) {
    size_t n = 0;
    for (uint8_t p = 0; p < PinGuard::kPins && n < max; ++p) {
        if (pins_.check(p, false) == BindError::Ok) out[n++] = {p, 0, false};
    }
    return n;
}

BindError GpioDriver::attach(uint64_t address, Role role) {
    const bool output = role == Role::Output;
    const BindError e = pins_.claim(address, output);
    if (e != BindError::Ok) return e;
    const uint8_t pin = static_cast<uint8_t>(address);
    if (output) {
        pinMode(pin, OUTPUT);  // the binding layer writes the value right after this
    } else {
        pinMode(pin, pin >= 34 ? INPUT : INPUT_PULLUP);
        inputs_[pin] = {};
    }
    return BindError::Ok;
}

void GpioDriver::detach(uint64_t address) {
    pinMode(static_cast<uint8_t>(address), INPUT);
    pins_.release(address);
}

bool GpioDriver::read(uint64_t address, float& value, Quality& quality) {
    Input& in = inputs_[address];
    const bool level = digitalRead(static_cast<uint8_t>(address)) == HIGH;
    if (in.stable == 0 || level != in.level) {
        in.level = level;
        in.stable = 1;
        in.reported = false;
        return false;
    }
    if (in.stable < kDebounce) ++in.stable;
    if (in.stable < kDebounce || in.reported) return false;
    in.reported = true;
    value = level != activeLow_ ? 1.0f : 0.0f;
    quality = Quality::Good;
    return true;
}

bool GpioDriver::write(uint64_t address, float value) {
    digitalWrite(static_cast<uint8_t>(address), value != 0 ? HIGH : LOW);
    return true;
}

}  // namespace mplc

#endif
