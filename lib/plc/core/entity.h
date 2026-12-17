// Non-template entity base. MQTT, Store, UI and the Registry hold EntityBase* and
// work through the virtual codec hooks without knowing the value type.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "node.h"
#include "options.h"
#include "osal.h"

namespace plc {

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

    Quality quality() const { return quality_.load(std::memory_order_acquire); }
    Millis lastUpdate() const { return updated_.load(std::memory_order_acquire); }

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

    /// Moves a pending remote write into the value. Returns true if one was applied.
    virtual bool applyPending() = 0;
    virtual bool hasPending() const = 0;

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

    // Written only while the typed base holds its value lock, so a locked read of
    // value, quality and timestamp is consistent. Lock-free reads see each field atomically.
    std::atomic<Quality> quality_;
    std::atomic<Millis> updated_{0};

private:
    friend class Registry;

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
    std::atomic<bool> changed_{false};
};

}  // namespace plc
