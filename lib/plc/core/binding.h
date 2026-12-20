// Runtime hardware binding: which driver and address backs each Sensor and Output.
//
// Every Sensor and Output in the tree is a channel, identified by its path. The table
// is stored in a KvStore (NVS) and can be changed while running (see commissioning.h).
// This service's task is the only place that touches I/O hardware:
//   sensors: driver reading -> DriverAccess::write, applied at the unit's next cycle
//   outputs: committed value -> driver, only when it changed
// Unbound sensors stay Unconfigured. Outputs are driven to their safe value before the
// first scan and when they are unbound.
#pragma once

#include <vector>

#include "driver.h"
#include "kv_store.h"
#include "roles.h"
#include "runtime.h"
#include "text.h"

namespace mplc {

class BindingManager : public Service {
public:
    static constexpr size_t kMaxBindings = 32;
    /// Default-binding address meaning "the first device found that is not bound yet".
    static constexpr uint64_t kFirstFound = ~0ull;
    using Label = Text<24>;
    using DriverId = Text<15>;

    /// Snapshot of one channel for listings.
    struct ChannelInfo {
        const char* path;
        Role role;
        ValueKind kind;
        Quality quality;
        const Driver* driver;  ///< nullptr if unbound
        uint64_t address;
        Label label;
    };

    explicit BindingManager(KvStore& store) : store_(store) {}

    // ---- before start ---------------------------------------------------------
    void addDriver(Driver& d) { drivers_.push_back(&d); }
    /// Used only while no valid table is stored.
    void addDefault(EntityBase& channel, const char* driverId, uint64_t address) {
        defaults_.push_back({&channel, driverId, address});
    }

    // ---- Service --------------------------------------------------------------
    bool begin(Runtime& runtime) override;
    void poll() override;
    void onStop() override { applyOutputs(); }

    // ---- any task except control tasks (may wait for an I/O pass) ----------------
    BindError bind(const char* path, const char* driverId, uint64_t address, const char* label);
    BindError unbind(const char* path);
    size_t scan(const char* driverId, FoundDevice* out, size_t max);
    /// Pushes changed outputs to the hardware now (before flashing an update).
    void applyOutputs();

    size_t channelCount() const { return channels_.size(); }
    ChannelInfo channel(size_t i);
    const std::vector<Driver*>& drivers() const { return drivers_; }
    Driver* driver(const char* id) const;

private:
    struct Channel {
        EntityBase* entity;
        const char* path;
        uint32_t hash;
        Driver* driver;
        uint64_t address;
        Label label;
        float written;
        bool hasWritten;
    };
    struct Default {
        EntityBase* entity;
        const char* driverId;
        uint64_t address;
    };
    struct Record {  // stored form; records of channels this firmware lacks are kept
        uint32_t channel;
        DriverId driver;
        uint64_t address;
        Label label;
    };
    using Guard = osal::LockGuard<osal::Mutex>;

    Channel* find(const char* path);
    const Channel* user(const Driver& d, uint64_t address) const;
    BindError attach(Channel& c, Driver& d, uint64_t address, const Label& label);
    void release(Channel& c);
    void writeOutputs();
    bool load();
    bool save();

    KvStore& store_;
    osal::Mutex lock_;
    std::vector<Driver*> drivers_;
    std::vector<Default> defaults_;
    std::vector<Channel> channels_;
    std::vector<Record> orphans_;
    std::vector<uint8_t> buffer_;
};

}  // namespace mplc
