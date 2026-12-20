// 74HC595 shift-register outputs. Address = bit number, 0 is Q0 of the first chip.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/driver.h"

namespace mplc {

class Hc595Driver : public Driver {
public:
    Hc595Driver(uint8_t dataPin, uint8_t clockPin, uint8_t latchPin, uint8_t chips)
        : data_(dataPin), clock_(clockPin), latch_(latchPin), chips_(chips > 4 ? 4 : chips) {}

    const char* id() const override { return "hc595"; }
    bool supports(Role role, ValueKind kind) const override {
        return role == Role::Output && kind == ValueKind::Bool;
    }
    bool begin() override;  ///< all outputs low
    size_t scan(FoundDevice* out, size_t max) override;
    BindError attach(uint64_t address, Role role) override;
    bool write(uint64_t address, float value) override;

private:
    void shift();

    uint8_t data_, clock_, latch_, chips_;
    uint32_t bits_ = 0;
};

}  // namespace mplc

#endif
