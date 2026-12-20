// DS18B20 scratchpad decoding (portable, host-tested).
#pragma once

#include <cstdint>

namespace mplc {

inline uint8_t oneWireCrc8(const uint8_t* p, int n) {
    uint8_t crc = 0;
    while (n--) {
        uint8_t b = *p++;
        for (int i = 0; i < 8; ++i, b >>= 1) {
            const bool mix = (crc ^ b) & 1;
            crc >>= 1;
            if (mix) crc ^= 0x8C;
        }
    }
    return crc;
}

/// Decodes the 9-byte scratchpad. False on a CRC error, an empty bus or the power-on
/// value (85 °C without a conversion).
inline bool decodeDs18b20(const uint8_t (&s)[9], float& celsius) {
    if (oneWireCrc8(s, 8) != s[8]) return false;
    if (s[4] == 0) return false;  // all zeros has a valid CRC; the config byte never is 0
    const int16_t raw = static_cast<int16_t>(s[0] | (s[1] << 8));
    if (raw == 0x0550 && s[6] == 0x0C) return false;
    celsius = raw / 16.0f;
    return celsius >= -55.0f && celsius <= 125.0f;
}

/// ROM id as a number whose 16 hex digits read like the usual "28c847fb05000048".
inline uint64_t romToAddress(const uint8_t (&rom)[8]) {
    uint64_t a = 0;
    for (uint8_t b : rom) a = a << 8 | b;
    return a;
}
inline void addressToRom(uint64_t a, uint8_t (&rom)[8]) {
    for (int i = 7; i >= 0; --i, a >>= 8) rom[i] = static_cast<uint8_t>(a);
}

}  // namespace mplc
