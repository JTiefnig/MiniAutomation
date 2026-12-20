// Non-template entity base. MQTT, Store, UI and the Registry hold EntityBase* and
// work through the virtual codec hooks without knowing the value type.
//
// Ownership and the two value copies
// ----------------------------------
// After start, an entity below a ControlUnit is owned by that unit's control task.
// It then holds two copies of its value:
//   - working:   read and written by the owning task during its cycle,
//   - committed: what every other task, MQTT, UI and persistence see.
// The owning task commits working -> committed at the end of each cycle, so its
// writes become visible to others in one step. Writes from any other context
// (drivers, other units, remote writes) are parked in the pending slot and
// applied at the start of the owner's next cycle. Entities with no owner
// (outside any ControlUnit, or before start) have one effective copy and
// writes apply immediately.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "node.h"
#include "options.h"
#include "osal.h"

namespace mplc {

/// Outcome of a remote write (MQTT /set, UI edit).
enum class WriteResult : uint8_t { Ok, NotWritable, ParseError, OutOfRange };

const char* toString(WriteResult r);

class EntityBase : public Node {
public:
    EntityBase* asEntity() override { return this; }
    const EntityBase* asEntity() const override { return this; }

    Role role() const { return role_; }
    ValueKind kind() const { return kind_; }
    const Options& options() const { return options_; }
    const char* label() const { return options_.label ? options_.label : name(); }
    bool isSecret() const { return options_.secret; }

    /// Remote access, derived from the role: Setpoints accept writes, secrets are never published.
    Access access() const;
    bool acceptsRemoteWrites() const { return access() != Access::ReadOnly; }

    // Effective exposure, resolved by Registry::freeze() from options, node defaults and role.
    bool mqtt() const { return mqtt_; }
    bool ha() const { return ha_; }
    bool persist() const { return persist_; }
    bool ui() const { return ui_; }
    /// NVS key (at most 15 characters), set by Registry::freeze() for persisted entities.
    const char* persistKey() const { return persistKey_; }

    /// Quality of the value this context sees (working copy for the owning task).
    Quality quality() const {
        return (inOwnerContext() ? workingQuality_ : quality_).load(std::memory_order_acquire);
    }
    Millis lastUpdate() const {
        return (inOwnerContext() ? workingUpdated_ : updated_).load(std::memory_order_acquire);
    }

    /// Owning control task id, 0 if none.
    uint8_t owner() const { return owner_; }
    bool inOwnerContext() const { return owner_ != 0 && osal::currentTaskId() == owner_; }

    /// Writes refused because they did not come from the owning task (Output, Status).
    uint32_t ownerViolations() const { return ownerViolations_.load(std::memory_order_relaxed); }

    // ---- runtime interface ----------------------------------------------------

    /// Assigns the owning task (runtime, before start). Syncs the working copy.
    virtual void bindOwner(uint8_t taskId) = 0;

    /// Publishes the working copy (owning task, end of cycle).
    virtual void commit() = 0;

    /// Forces the safe value and refuses all further writes (Output only; others ignore it).
    virtual void latchSafe() {}
    bool latched() const { return latched_.load(std::memory_order_acquire); }

    /// Increments on every significant change of value or quality. Readers such as the
    /// MQTT bridge remember the last version they handled to detect changes cheaply.
    uint32_t version() const { return version_.load(std::memory_order_acquire); }

    /// Returns true once per batch of changes; the runtime uses it for change events.
    bool takeChanged() { return changed_.exchange(false, std::memory_order_acq_rel); }

    /// Remote writes rejected so far (parse errors, out of range, not writable).
    uint32_t rejectedWrites() const { return rejected_.load(std::memory_order_relaxed); }

    /// Current value as text. Ignores `secret`: adapters must check isSecret() before publishing.
    virtual bool encode(char* buf, size_t len) const = 0;

    /// Remote write: decode and validate text, then park it in the pending slot.
    /// The value itself changes only when the runtime calls applyPending().
    virtual WriteResult submit(const char* text) = 0;

    /// Moves a pending write into the value. For an owned entity this must run in the
    /// owning task (it then also commits); elsewhere it does nothing and returns false.
    /// Returns true if a pending write was applied.
    virtual bool applyPending() = 0;
    virtual bool hasPending() const = 0;

    /// Value for persistence: enums by name, text as characters, the rest as raw bytes.
    /// False if it needs more than cap bytes.
    virtual bool saveValue(uint8_t* buf, size_t cap, size_t& len) const = 0;
    /// Sets a stored value if it is valid for this type and range. Before the tasks start only.
    virtual bool restoreValue(const uint8_t* data, size_t len) = 0;

    /// Enum display names, or nullptr for non-enum values.
    virtual const char* const* enumNames(size_t& count) const {
        count = 0;
        return nullptr;
    }

protected:
    EntityBase(Node* parent, const char* name, Role role, ValueKind kind, const Options& options,
               Quality initialQuality);

    WriteResult reject(WriteResult r) {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        return r;
    }

    /// Called by the typed base after the value lock is released.
    void markChanged() {
        version_.fetch_add(1, std::memory_order_acq_rel);
        changed_.store(true, std::memory_order_release);
    }

    void countOwnerViolation() { ownerViolations_.fetch_add(1, std::memory_order_relaxed); }

    // Written only while the typed base holds its value lock, so a locked read of
    // value, quality and timestamp is consistent. Lock-free reads see each field atomically.
    std::atomic<Quality> quality_;  // committed
    std::atomic<Millis> updated_{0};
    std::atomic<Quality> workingQuality_;
    std::atomic<Millis> workingUpdated_{0};
    std::atomic<bool> latched_{false};
    uint8_t owner_ = 0;  // set before control tasks start, read-only afterwards

private:
    friend class Registry;
    friend struct DriverAccess;

    // Numeric view for the hardware binding layer (bool is 0/1); reached via DriverAccess.
    virtual bool ioWrite(float, Quality) { return false; }  // Sensor
    virtual bool ioQuality(Quality) { return false; }       // Sensor
    virtual bool ioRead(float&) const { return false; }     // Output
    virtual float ioSafe() const { return 0; }              // Output

    Options options_;
    Role role_;
    ValueKind kind_;
    bool mqtt_ = false;
    bool ha_ = false;
    bool persist_ = false;
    bool ui_ = false;
    char persistKey_[16] = {};
    std::atomic<uint32_t> version_{0};
    std::atomic<uint32_t> rejected_{0};
    std::atomic<uint32_t> ownerViolations_{0};
    std::atomic<bool> changed_{false};
};

}  // namespace mplc
