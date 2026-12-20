#include "driver.h"

#include "codec.h"

namespace mplc {

const char* toString(BindError e) {
    switch (e) {
        case BindError::Ok: return "ok";
        case BindError::UnknownChannel: return "unknown channel";
        case BindError::UnknownDriver: return "unknown driver";
        case BindError::WrongType: return "driver does not support this channel type";
        case BindError::BadAddress: return "invalid address";
        case BindError::AddressInUse: return "address already bound";
        case BindError::PinReserved: return "pin already in use";
        case BindError::PinUnsafe: return "pin not safe for this use";
        case BindError::TableFull: return "binding table full";
        case BindError::StoreFailed: return "active but not saved";
    }
    return "?";
}

bool Driver::formatAddress(uint64_t address, char* buf, size_t len) const {
    return codec::encodeUnsigned(address, buf, len);
}

bool Driver::parseAddress(const char* text, uint64_t& address) const {
    return codec::decodeUnsigned(text, address);
}

bool PinGuard::reserve(uint8_t pin) {
    if (pin >= kPins || (used_ >> pin & 1)) return false;
    used_ |= 1ull << pin;
    return true;
}

BindError PinGuard::check(uint64_t pin, bool output) const {
    // 20, 24 and 28..31 do not exist; 6..11 drive the flash chip.
    if (pin >= kPins || pin == 20 || pin == 24 || (pin >= 28 && pin <= 31)) return BindError::BadAddress;
    if (used_ >> pin & 1) return BindError::PinReserved;
    if (pin >= 6 && pin <= 11) return BindError::PinUnsafe;
    if (output && pin >= 34) return BindError::PinUnsafe;
    const bool strapping = pin == 0 || pin == 2 || pin == 5 || pin == 12 || pin == 15;
    if (strapping && !(strappingOk_ >> pin & 1)) return BindError::PinUnsafe;
    return BindError::Ok;
}

BindError PinGuard::claim(uint64_t pin, bool output) {
    const BindError e = check(pin, output);
    if (e == BindError::Ok) used_ |= 1ull << pin;
    return e;
}

void PinGuard::release(uint64_t pin) {
    if (pin < kPins) used_ &= ~(1ull << pin);
}

}  // namespace mplc
