// Key-value storage interface (NVS on the device, memory in tests) and the CRC-32
// used to detect damaged records.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mplc {

class KvStore {
public:
    virtual ~KvStore() = default;
    /// Reads key into buf. Returns the record size, or 0 if missing, too large or unreadable.
    virtual size_t load(const char* key, void* buf, size_t len) = 0;
    virtual bool save(const char* key, const void* data, size_t len) = 0;
    /// Erases every record.
    virtual bool clear() = 0;
};

inline uint32_t crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

}  // namespace mplc
