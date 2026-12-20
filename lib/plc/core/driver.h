// Hardware driver interface and ESP32 pin rules.
//
// A driver serves many addresses (shift-register bits, GPIO numbers, 1-Wire ROM ids).
// The binding layer calls every method from one task at a time, so drivers need no locks.
#pragma once

#include <cstddef>
#include <cstdint>

#include "options.h"
#include "osal.h"

namespace mplc {

enum class BindError : uint8_t {
    Ok,
    UnknownChannel,
    UnknownDriver,
    WrongType,       ///< the driver cannot serve this kind of channel
    BadAddress,
    AddressInUse,
    PinReserved,     ///< used by the board (display, buses) or another driver
    PinUnsafe,       ///< flash pin, input-only pin as output, or strapping pin
    TableFull,
    StoreFailed,     ///< active now, but not saved
};
const char* toString(BindError e);

struct FoundDevice {
    uint64_t address;
    float reading;
    bool hasReading;
};

class Driver {
public:
    virtual ~Driver() = default;

    /// Short stable id stored in bindings, at most 15 characters.
    virtual const char* id() const = 0;
    virtual bool supports(Role role, ValueKind kind) const = 0;

    /// Once before use. Output drivers must put their hardware into the off state here.
    virtual bool begin() { return true; }
    /// Lists devices or usable addresses. May take some milliseconds.
    virtual size_t scan(FoundDevice* out, size_t max) = 0;

    virtual BindError attach(uint64_t address, Role role) = 0;
    virtual void detach(uint64_t address) { (void)address; }

    /// Background work (e.g. starting conversions), called every I/O pass. Must not block long.
    virtual void poll() {}
    /// Fetches a new reading. Returns false if there is nothing new since the last call.
    virtual bool read(uint64_t address, float& value, Quality& quality) {
        (void)address, (void)value, (void)quality;
        return false;
    }
    virtual bool write(uint64_t address, float value) {
        (void)address, (void)value;
        return false;
    }

    // Address text form: decimal by default; 1-Wire uses 16 hex digits.
    virtual bool formatAddress(uint64_t address, char* buf, size_t len) const;
    virtual bool parseAddress(const char* text, uint64_t& address) const;
};

/// Who uses which GPIO, and which pins are unsafe on the ESP32.
class PinGuard {
public:
    static constexpr uint8_t kPins = 40;

    /// Claims a pin for the board itself, without safety checks. False if already taken.
    bool reserve(uint8_t pin);
    BindError claim(uint64_t pin, bool output);
    void release(uint64_t pin);
    BindError check(uint64_t pin, bool output) const;

    /// Permits a strapping pin (0, 2, 5, 12, 15): its level at reset selects the boot mode.
    void allowStrapping(uint8_t pin) {
        if (pin < kPins) strappingOk_ |= 1ull << pin;
    }

private:
    uint64_t used_ = 0;
    uint64_t strappingOk_ = 0;
};

}  // namespace mplc
