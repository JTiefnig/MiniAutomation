// Typed, thread-safe value storage shared by all role classes.
//
// Values are copied in and out under a lock; no reference to the stored value ever
// leaves it. Values up to 8 bytes use a spinlock, larger ones (Text<N>, structs) a mutex.
// Change notification (version, changed flag) happens after the lock is released.
#pragma once

#include <cmath>
#include <cstring>
#include <type_traits>

#include "codec.h"
#include "entity.h"

namespace plc {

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
    T get() const {
        Guard g(lock_);
        return value_;
    }

    operator T() const { return get(); }  // NOLINT: lets logic read entities like plain values

    Sample<T> sample() const {
        Guard g(lock_);
        return {value_, quality_.load(std::memory_order_relaxed), updated_.load(std::memory_order_relaxed)};
    }

    bool encode(char* buf, size_t len) const override { return codec::encode(get(), buf, len); }

    WriteResult submit(const char* text) override {
        if (!acceptsRemoteWrites()) return reject(WriteResult::NotWritable);
        T v{};
        if (!codec::decode(text, v)) return reject(WriteResult::ParseError);
        if (!inRange(v)) return reject(WriteResult::OutOfRange);
        Guard g(lock_);
        pending_ = v;
        hasPending_ = true;
        return WriteResult::Ok;
    }

    bool applyPending() override {
        T v;
        {
            Guard g(lock_);
            if (!hasPending_) return false;
            v = pending_;
            hasPending_ = false;
        }
        store(v, Quality::Good);
        return true;
    }

    bool hasPending() const override {
        Guard g(lock_);
        return hasPending_;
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
    TypedEntity(Node* parent, const char* name, T initial, Role role, const Options& options,
                Quality initialQuality = Quality::Good)
        : EntityBase(parent, name, role, valueKindOf<T>(), options, initialQuality),
          value_(initial),
          lastSignificant_(initial),
          pending_(initial) {}

    /// Stores v with quality q. Returns true if this was a significant change
    /// (beyond the deadband, or a quality change).
    bool store(const T& v, Quality q = Quality::Good) {
        const Millis t = now();
        bool significant;
        {
            Guard g(lock_);
            significant = differs(v, lastSignificant_) || quality_.load(std::memory_order_relaxed) != q;
            value_ = v;
            if (significant) lastSignificant_ = v;
            quality_.store(q, std::memory_order_release);
            updated_.store(t, std::memory_order_release);
        }
        if (significant) markChanged();
        return significant;
    }

    /// Changes only the quality, keeping the value (e.g. a sensor going Invalid).
    void storeQuality(Quality q) {
        bool changed;
        {
            Guard g(lock_);
            changed = quality_.load(std::memory_order_relaxed) != q;
            quality_.store(q, std::memory_order_release);
        }
        if (changed) markChanged();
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

    mutable Lock lock_;
    T value_;
    T lastSignificant_;  // value at the last version bump, the deadband reference
    T pending_;          // remote write waiting for the next scan cycle
    bool hasPending_ = false;
};

}  // namespace plc
