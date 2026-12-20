// Typed, thread-safe value storage shared by all role classes.
//
// Values are copied in and out under a lock; no reference to the stored value ever
// leaves it. Values up to 8 bytes use a spinlock, larger ones (Text<N>, structs) a mutex.
// Change notification (version, changed flag) happens after the lock is released.
//
// Each entity keeps a working and a committed copy; see entity.h for who sees which.
#pragma once

#include <cmath>
#include <cstring>
#include <type_traits>

#include "codec.h"
#include "entity.h"

namespace mplc {

/// Value with the quality and timestamp it was written with, read in one locked copy.
template <class T>
struct Sample {
    T value;
    Quality quality;
    Millis timestamp;
};

template <class T>
constexpr ValueKind valueKindOf() {
    if constexpr (std::is_same<T, bool>::value) return ValueKind::Bool;
    else if constexpr (std::is_enum<T>::value) return ValueKind::Enum;
    else if constexpr (std::is_integral<T>::value) return ValueKind::Int;
    else if constexpr (std::is_floating_point<T>::value) return ValueKind::Float;
    else if constexpr (IsText<T>::value) return ValueKind::Text;
    else return ValueKind::Other;
}

template <class T>
class TypedEntity : public EntityBase {
    static_assert(std::is_trivially_copyable<T>::value,
                  "entity values must be trivially copyable; use Text<N> for strings");

public:
    /// The owning task reads its working copy; everyone else the committed one.
    T get() const {
        Guard g(lock_);
        return inOwnerContext() ? working_ : committed_;
    }

    operator T() const { return get(); }  // NOLINT: lets logic read entities like plain values

    Sample<T> sample() const {
        Guard g(lock_);
        if (inOwnerContext()) {
            return {working_, workingQuality_.load(std::memory_order_relaxed),
                    workingUpdated_.load(std::memory_order_relaxed)};
        }
        return {committed_, quality_.load(std::memory_order_relaxed), updated_.load(std::memory_order_relaxed)};
    }

    bool encode(char* buf, size_t len) const override { return codec::encode(get(), buf, len); }

    WriteResult submit(const char* text) override {
        if (!acceptsRemoteWrites()) return reject(WriteResult::NotWritable);
        T v{};
        if (!codec::decode(text, v)) return reject(WriteResult::ParseError);
        if (!inRange(v)) return reject(WriteResult::OutOfRange);
        park(v, Quality::Good);
        return WriteResult::Ok;
    }

    bool applyPending() override {
        if (owner_ != 0 && !inOwnerContext()) return false;
        T v;
        Quality q;
        {
            Guard g(lock_);
            if (!hasPending_) return false;
            v = pending_;
            q = pendingQuality_;
            hasPending_ = false;
        }
        if (owner_ == 0) {
            writeCommitted(v, q);
        } else {
            writeWorking(v, q);
            commit();  // runs before any unit this cycle, so publishing it now is safe
        }
        return true;
    }

    bool hasPending() const override {
        Guard g(lock_);
        return hasPending_;
    }

    void bindOwner(uint8_t taskId) override {
        Guard g(lock_);
        owner_ = taskId;
        working_ = committed_;
        workingQuality_.store(quality_.load(std::memory_order_relaxed), std::memory_order_release);
        workingUpdated_.store(updated_.load(std::memory_order_relaxed), std::memory_order_release);
        dirty_ = false;
    }

    void commit() override {
        bool significant;
        {
            Guard g(lock_);
            if (!dirty_) return;
            dirty_ = false;
            const Quality q = workingQuality_.load(std::memory_order_relaxed);
            significant = differs(working_, lastSignificant_) || quality_.load(std::memory_order_relaxed) != q;
            committed_ = working_;
            if (significant) lastSignificant_ = working_;
            quality_.store(q, std::memory_order_release);
            updated_.store(workingUpdated_.load(std::memory_order_relaxed), std::memory_order_release);
        }
        if (significant) markChanged();
    }

    bool saveValue(uint8_t* buf, size_t cap, size_t& len) const override {
        const T v = get();
        const void* src = &v;
        len = sizeof(T);
        if constexpr (IsText<T>::value) {
            src = v.c_str();
            len = v.size();
        } else if constexpr (std::is_enum<T>::value && EnumNames<T>::defined) {
            if (static_cast<size_t>(v) >= EnumNames<T>::count) return false;
            src = EnumNames<T>::names[static_cast<size_t>(v)];
            len = std::strlen(EnumNames<T>::names[static_cast<size_t>(v)]);
        }
        if (len > cap) return false;
        std::memcpy(buf, src, len);
        return true;
    }

    bool restoreValue(const uint8_t* data, size_t len) override {
        T v{};
        if constexpr (IsText<T>::value || (std::is_enum<T>::value && EnumNames<T>::defined)) {
            char text[256];
            if (len >= sizeof text || std::memchr(data, 0, len)) return false;
            std::memcpy(text, data, len);
            text[len] = '\0';
            if (!codec::decode(text, v)) return false;
        } else {
            if (len != sizeof(T)) return false;
            if constexpr (std::is_same<T, bool>::value) {
                if (data[0] > 1) return false;
            }
            std::memcpy(&v, data, len);
            if constexpr (std::is_floating_point<T>::value) {
                if (!std::isfinite(v)) return false;
            }
        }
        if (!inRange(v)) return false;
        writeCommitted(v, Quality::Good);
        return true;
    }

    const char* const* enumNames(size_t& count) const override {
        if constexpr (std::is_enum<T>::value && EnumNames<T>::defined) {
            count = EnumNames<T>::count;
            return EnumNames<T>::names;
        } else {
            return EntityBase::enumNames(count);
        }
    }

protected:
    /// What a write from outside the owning task does.
    enum class Foreign : uint8_t {
        Defer,   ///< park it in the pending slot for the owner's next cycle
        Reject,  ///< refuse and count an owner violation (Output, Status)
    };

    TypedEntity(Node* parent, const char* name, T initial, Role role, const Options& options,
                Quality initialQuality = Quality::Good)
        : EntityBase(parent, name, role, valueKindOf<T>(), options, initialQuality),
          committed_(initial),
          working_(initial),
          lastSignificant_(initial),
          pending_(initial) {}

    /// Local write with quality q. Returns false if it was refused.
    bool store(const T& v, Quality q = Quality::Good, Foreign foreign = Foreign::Defer) {
        if (owner_ == 0) {
            writeCommitted(v, q);
        } else if (inOwnerContext()) {
            writeWorking(v, q);
        } else if (foreign == Foreign::Reject) {
            countOwnerViolation();
            return false;
        } else {
            park(v, q);
        }
        return true;
    }

    /// Changes only the quality, keeping the value (e.g. a sensor going Invalid).
    void storeQuality(Quality q) {
        T v;
        {
            Guard g(lock_);
            v = hasPending_ ? pending_ : (inOwnerContext() ? working_ : committed_);
        }
        store(v, q);
    }

    /// Sets v in both copies and refuses every later write.
    void latch(const T& v) {
        bool significant;
        {
            Guard g(lock_);
            latched_.store(true, std::memory_order_release);
            hasPending_ = false;
            dirty_ = false;
            const Millis t = now();
            significant = differs(v, lastSignificant_) || quality_.load(std::memory_order_relaxed) != Quality::Good;
            committed_ = working_ = v;
            if (significant) lastSignificant_ = v;
            quality_.store(Quality::Good, std::memory_order_release);
            workingQuality_.store(Quality::Good, std::memory_order_release);
            updated_.store(t, std::memory_order_release);
            workingUpdated_.store(t, std::memory_order_release);
        }
        if (significant) markChanged();
    }

    bool inRange(const T& v) const {
        if constexpr (std::is_arithmetic<T>::value && !std::is_same<T, bool>::value) {
            const double d = static_cast<double>(v);
            const Options& o = options();
            if (!std::isnan(o.min) && d < o.min) return false;
            if (!std::isnan(o.max) && d > o.max) return false;
        }
        return true;
    }

    T clampToRange(T v) const {
        if constexpr (std::is_arithmetic<T>::value && !std::is_same<T, bool>::value) {
            const Options& o = options();
            if (!std::isnan(o.min) && static_cast<double>(v) < o.min) v = static_cast<T>(o.min);
            if (!std::isnan(o.max) && static_cast<double>(v) > o.max) v = static_cast<T>(o.max);
        }
        return v;
    }

private:
    using Lock = typename std::conditional<(sizeof(T) <= 8), osal::SpinLock, osal::Mutex>::type;
    using Guard = osal::LockGuard<Lock>;

    bool differs(const T& a, const T& b) const {
        if constexpr (std::is_arithmetic<T>::value && !std::is_same<T, bool>::value) {
            const float band = options().deadband;
            if (band > 0) return std::fabs(static_cast<double>(a) - static_cast<double>(b)) >= band;
            return a != b;
        } else if constexpr (std::is_same<T, bool>::value || std::is_enum<T>::value || IsText<T>::value) {
            return a != b;
        } else {
            return std::memcmp(&a, &b, sizeof(T)) != 0;
        }
    }

    /// No owner: the committed copy is the only copy.
    void writeCommitted(const T& v, Quality q) {
        const Millis t = now();
        bool significant;
        {
            Guard g(lock_);
            if (latched_.load(std::memory_order_relaxed)) return;
            significant = differs(v, lastSignificant_) || quality_.load(std::memory_order_relaxed) != q;
            committed_ = working_ = v;
            if (significant) lastSignificant_ = v;
            quality_.store(q, std::memory_order_release);
            workingQuality_.store(q, std::memory_order_release);
            updated_.store(t, std::memory_order_release);
            workingUpdated_.store(t, std::memory_order_release);
        }
        if (significant) markChanged();
    }

    /// Owning task during its cycle: only the working copy changes until commit().
    void writeWorking(const T& v, Quality q) {
        const Millis t = now();
        Guard g(lock_);
        if (latched_.load(std::memory_order_relaxed)) return;
        working_ = v;
        workingQuality_.store(q, std::memory_order_release);
        workingUpdated_.store(t, std::memory_order_release);
        dirty_ = true;
    }

    void park(const T& v, Quality q) {
        Guard g(lock_);
        if (latched_.load(std::memory_order_relaxed)) return;
        pending_ = v;
        pendingQuality_ = q;
        hasPending_ = true;
    }

    mutable Lock lock_;
    T committed_;        // visible to everyone except the owning task
    T working_;          // the owning task's copy during its cycle
    T lastSignificant_;  // committed value at the last version bump, the deadband reference
    T pending_;          // write from outside the owning task, waiting for its next cycle
    Quality pendingQuality_ = Quality::Good;
    bool hasPending_ = false;
    bool dirty_ = false;  // working differs from what was last committed
};

}  // namespace mplc
