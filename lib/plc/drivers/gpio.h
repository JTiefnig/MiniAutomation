// ESP32 GPIO pins as binary inputs and outputs. Address = GPIO number.
// Inputs use the internal pull-up where there is one, are active low (button to ground)
// and debounced over three I/O passes. Pins are checked and claimed through the PinGuard.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/driver.h"

namespace mplc {

class GpioDriver : public Driver {
public:
    explicit GpioDriver(PinGuard& pins, bool inputsActiveLow = true) : pins_(pins), activeLow_(inputsActiveLow) {}

    const char* id() const override { return "gpio"; }
    bool supports(Role role, ValueKind kind) const override {
        return kind == ValueKind::Bool && (role == Role::Sensor || role == Role::Output);
    }
    size_t scan(FoundDevice* out, size_t max) override;  ///< pins free to use
    BindError attach(uint64_t address, Role role) override;
    void detach(uint64_t address) override;
    bool read(uint64_t address, float& value, Quality& quality) override;
    bool write(uint64_t address, float value) override;

private:
    static constexpr uint8_t kDebounce = 3;
    struct Input {
        bool level;
        bool reported;
        uint8_t stable;
    };

    PinGuard& pins_;
    bool activeLow_;
    Input inputs_[PinGuard::kPins] = {};
};

}  // namespace mplc

#endif
