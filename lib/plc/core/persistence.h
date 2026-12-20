// Persistence: keeps `persist` entities (Setpoints by default) across restarts.
//
// Boot order: code default, then the stored value if its record is intact, of the same
// type and still inside the entity's range; then remote writes. Add this service before
// all others, so that they and every ControlUnit::setup() already see restored values.
//
// A change is written 5 s after the last one, but at most 60 s after the first, and only
// if it differs from what is stored: flash wears out. Defaults are never written, so a
// new firmware can change them. Enums are stored by name and survive reordering.
//
// The key is Options::key, else a hash of the path: renaming or moving an entity without
// a fixed key loses its stored value.
#pragma once

#include <atomic>
#include <vector>

#include "kv_store.h"
#include "runtime.h"

namespace mplc {

class Persistence : public Service {
public:
    static constexpr Millis kDebounce = 5000;
    static constexpr Millis kMaxDelay = 60000;
    static constexpr size_t kMaxValue = 250;  ///< bytes; start() fails if a persisted type is larger

    explicit Persistence(KvStore& store) : store_(store) {}

    bool begin(Runtime& runtime) override;
    void poll() override;
    void onStop() override { flush(); }

    /// Writes unsaved changes now, e.g. before a restart.
    void flush();

    /// Erases everything in the store (values, credentials, hardware bindings) and stops
    /// saving. Restart the device afterwards.
    bool factoryReset();

    /// Damaged or unusable records met at boot; their entities kept the code default.
    uint32_t loadErrors() const { return loadErrors_.load(std::memory_order_relaxed); }
    uint32_t saveErrors() const { return saveErrors_.load(std::memory_order_relaxed); }

private:
    struct Item {
        EntityBase* entity;
        uint32_t seen;       // version last looked at
        uint32_t storedCrc;  // of the stored record, 0 if none
        bool dirty;
        Millis firstChange;
        Millis lastChange;
    };
    using Guard = osal::LockGuard<osal::Mutex>;

    bool encodeRecord(const EntityBase& e, size_t& len);
    bool restore(Item& item);
    void save(Item& item);

    KvStore& store_;
    osal::Mutex lock_;
    std::vector<Item> items_;
    uint8_t buffer_[kMaxValue + 6];
    bool closed_ = false;
    std::atomic<uint32_t> loadErrors_{0};
    std::atomic<uint32_t> saveErrors_{0};
};

}  // namespace mplc
