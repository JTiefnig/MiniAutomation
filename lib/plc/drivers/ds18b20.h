// DS18B20 temperature sensors: any number (up to 16) on one 1-Wire pin.
// Conversions run in the background, every 2 s for all sensors at once; no call waits
// for one. A sensor turns Invalid after three failed readings in a row.
#pragma once

#if defined(ESP_PLATFORM)

#include <OneWire.h>

#include "../core/driver.h"

namespace mplc {

class Ds18b20Driver : public Driver {
public:
    static constexpr size_t kMaxSensors = 16;

    explicit Ds18b20Driver(uint8_t pin) : bus_(pin) {}

    const char* id() const override { return "ds18b20"; }
    bool supports(Role role, ValueKind kind) const override {
        return role == Role::Sensor && kind == ValueKind::Float;
    }
    bool begin() override;
    /// Searches the bus. A newly connected sensor has a reading from the next scan on.
    size_t scan(FoundDevice* out, size_t max) override;
    BindError attach(uint64_t address, Role role) override;
    void poll() override;
    bool read(uint64_t address, float& value, Quality& quality) override;

    bool formatAddress(uint64_t address, char* buf, size_t len) const override;
    bool parseAddress(const char* text, uint64_t& address) const override;

private:
    struct Device {
        uint64_t address;
        float value;
        uint8_t failures;
        bool present;  // seen in the last search
        bool hasValue;
        bool fresh;    // not yet fetched by read()
    };
    Device* add(uint64_t address);
    void search();
    void readDevice(Device& d);

    OneWire bus_;
    Device devices_[kMaxSensors];
    size_t count_ = 0;
    size_t reading_ = 0;
    bool converting_ = false;
    Millis startedAt_ = 0;
};

}  // namespace mplc

#endif
