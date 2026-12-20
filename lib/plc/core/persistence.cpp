#include "persistence.h"

namespace mplc {
namespace {

// Record: version, value kind, value bytes, CRC-32 (little endian) of everything before it.
constexpr uint8_t kVersion = 1;
constexpr size_t kHeader = 2;
constexpr size_t kCrc = 4;

uint32_t readCrc(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

}  // namespace

bool Persistence::encodeRecord(const EntityBase& e, size_t& len) {
    size_t n = 0;
    if (!e.saveValue(buffer_ + kHeader, kMaxValue, n)) return false;
    buffer_[0] = kVersion;
    buffer_[1] = static_cast<uint8_t>(e.kind());
    const uint32_t crc = crc32(buffer_, kHeader + n);
    for (size_t i = 0; i < kCrc; ++i) buffer_[kHeader + n + i] = static_cast<uint8_t>(crc >> (8 * i));
    len = kHeader + n + kCrc;
    return true;
}

bool Persistence::restore(Item& item) {
    const size_t n = store_.load(item.entity->persistKey(), buffer_, sizeof buffer_);
    if (n == 0) return true;  // nothing stored
    if (n < kHeader + kCrc) return false;
    const uint32_t crc = readCrc(buffer_ + n - kCrc);
    if (crc != crc32(buffer_, n - kCrc) || buffer_[0] != kVersion ||
        buffer_[1] != static_cast<uint8_t>(item.entity->kind()) ||
        !item.entity->restoreValue(buffer_ + kHeader, n - kHeader - kCrc)) {
        return false;
    }
    item.storedCrc = crc;
    return true;
}

bool Persistence::begin(Runtime& runtime) {
    Guard g(lock_);
    const Registry& reg = runtime.registry();
    for (size_t i = 0; i < reg.size(); ++i) {
        EntityBase& e = reg.at(i);
        if (!e.persist()) continue;
        size_t len = 0;
        if (!encodeRecord(e, len)) return false;  // type too large
        Item item{&e, 0, 0, false, 0, 0};
        if (!restore(item)) loadErrors_.fetch_add(1, std::memory_order_relaxed);
        item.seen = e.version();
        items_.push_back(item);
    }
    return true;
}

void Persistence::save(Item& item) {
    size_t len = 0;
    if (!encodeRecord(*item.entity, len)) return;
    const uint32_t crc = readCrc(buffer_ + len - kCrc);
    if (crc != item.storedCrc) {
        if (!store_.save(item.entity->persistKey(), buffer_, len)) {
            saveErrors_.fetch_add(1, std::memory_order_relaxed);
            item.firstChange = item.lastChange = now();  // stays dirty: try again later
            return;
        }
        item.storedCrc = crc;
    }
    item.dirty = false;
}

void Persistence::poll() {
    Guard g(lock_);
    if (closed_) return;
    const Millis t = now();
    for (Item& item : items_) {
        const uint32_t v = item.entity->version();
        if (v != item.seen) {
            item.seen = v;
            item.lastChange = t;
            if (!item.dirty) item.firstChange = t;
            item.dirty = true;
        }
        if (item.dirty && (t - item.lastChange >= kDebounce || t - item.firstChange >= kMaxDelay)) save(item);
    }
}

void Persistence::flush() {
    Guard g(lock_);
    if (closed_) return;
    for (Item& item : items_) {
        const uint32_t v = item.entity->version();
        if (!item.dirty && v == item.seen) continue;
        item.seen = v;
        item.dirty = true;
        save(item);
    }
}

bool Persistence::factoryReset() {
    Guard g(lock_);
    closed_ = true;
    return store_.clear();
}

}  // namespace mplc
