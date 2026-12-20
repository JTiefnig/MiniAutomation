#if defined(ESP_PLATFORM)

#include "ds18b20.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ds18b20_codec.h"

namespace mplc {
namespace {
constexpr Millis kPeriod = 2000;
constexpr Millis kConversion = 750;  // 12 bit
constexpr uint8_t kMaxFailures = 3;
constexpr uint8_t kFamily = 0x28;
}  // namespace

bool Ds18b20Driver::begin() {
    search();
    startedAt_ = now() - kPeriod;  // first conversion at the first poll
    return true;                   // an empty bus is not an error
}

Ds18b20Driver::Device* Ds18b20Driver::add(uint64_t address) {
    for (size_t i = 0; i < count_; ++i) {
        if (devices_[i].address == address) return &devices_[i];
    }
    if (count_ == kMaxSensors) return nullptr;
    devices_[count_] = {address, 0, 0, false, false, false};
    return &devices_[count_++];
}

void Ds18b20Driver::search() {
    for (size_t i = 0; i < count_; ++i) devices_[i].present = false;
    uint8_t rom[8];
    bus_.reset_search();
    while (bus_.search(rom)) {
        if (rom[0] != kFamily || oneWireCrc8(rom, 7) != rom[7]) continue;
        if (Device* d = add(romToAddress(rom))) d->present = true;
    }
    if (converting_) {  // the search disturbed a running conversion: start over
        converting_ = false;
        startedAt_ = now() - kPeriod;
    }
}

size_t Ds18b20Driver::scan(FoundDevice* out, size_t max) {
    search();
    size_t n = 0;
    for (size_t i = 0; i < count_ && n < max; ++i) {
        const Device& d = devices_[i];
        if (d.present) out[n++] = {d.address, d.value, d.hasValue && d.failures == 0};
    }
    return n;
}

BindError Ds18b20Driver::attach(uint64_t address, Role) {
    uint8_t rom[8];
    addressToRom(address, rom);
    if (rom[0] != kFamily || oneWireCrc8(rom, 7) != rom[7]) return BindError::BadAddress;
    Device* d = add(address);  // may be absent now and appear later
    if (!d) return BindError::TableFull;
    d->fresh = d->hasValue;
    return BindError::Ok;
}

void Ds18b20Driver::poll() {
    const Millis t = now();
    if (!converting_) {
        if (t - startedAt_ < kPeriod || count_ == 0) return;
        startedAt_ = t;
        bus_.reset();
        bus_.skip();
        bus_.write(0x44, 1);  // convert; keep the line driven for parasite-powered sensors
        converting_ = true;
        reading_ = 0;
        return;
    }
    if (t - startedAt_ < kConversion) return;
    if (reading_ < count_) readDevice(devices_[reading_++]);  // one per pass, about 10 ms
    if (reading_ >= count_) converting_ = false;
}

void Ds18b20Driver::readDevice(Device& d) {
    uint8_t rom[8], s[9];
    addressToRom(d.address, rom);
    float v = 0;
    bool ok = bus_.reset();
    if (ok) {
        bus_.select(rom);
        bus_.write(0xBE);
        bus_.read_bytes(s, sizeof s);
        ok = decodeDs18b20(s, v);
    }
    if (ok) {
        d.value = v;
        d.hasValue = true;
        d.failures = 0;
        d.fresh = true;
    } else if (d.failures < kMaxFailures && ++d.failures == kMaxFailures) {
        d.fresh = true;  // report Invalid once
    }
}

bool Ds18b20Driver::read(uint64_t address, float& value, Quality& quality) {
    for (size_t i = 0; i < count_; ++i) {
        Device& d = devices_[i];
        if (d.address != address) continue;
        if (!d.fresh) return false;
        d.fresh = false;
        value = d.value;
        quality = d.failures >= kMaxFailures ? Quality::Invalid : Quality::Good;
        return true;
    }
    return false;
}

bool Ds18b20Driver::formatAddress(uint64_t address, char* buf, size_t len) const {
    const int n = std::snprintf(buf, len, "%08lx%08lx", static_cast<unsigned long>(address >> 32),
                                static_cast<unsigned long>(address & 0xFFFFFFFFu));
    return n > 0 && static_cast<size_t>(n) < len;
}

bool Ds18b20Driver::parseAddress(const char* text, uint64_t& address) const {
    if (std::strlen(text) != 16) return false;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(text, &end, 16);
    if (*end) return false;
    address = v;
    return true;
}

}  // namespace mplc

#endif
