// The entity classes applications use. A class stands for a role, meaning who may
// write the value; MQTT, Home Assistant, persistence and UI are option flags, never classes.
//
// | Class         | Who writes it                  | Defaults                              |
// |---------------|--------------------------------|---------------------------------------|
// | Variable<T>   | any control unit               | internal: not on MQTT, not persisted  |
// | Sensor<T>     | its input driver only          | quality starts Unconfigured           |
// | Setpoint<T>   | MQTT, UI and logic             | persisted, accepts remote writes      |
// | Output<T>     | the owning control unit        | must declare a safe value             |
// | Status<E>     | the owning control unit        | enum with display names, read-only    |
#pragma once

#include "typed_entity.h"

namespace mplc {

/// Internal value shared between control units. Never exposed unless its own options say so.
template <class T>
class Variable : public TypedEntity<T> {
public:
    Variable(Node* parent, const char* name, T initial = T{}, const Options& options = {})
        : TypedEntity<T>(parent, name, initial, Role::Variable, options) {}

    void set(const T& v) { this->store(v); }
    Variable& operator=(const T& v) {
        set(v);
        return *this;
    }
};

/// Measurement or binary input. Logic can only read it; drivers write through DriverAccess.
template <class T>
class Sensor : public TypedEntity<T> {
public:
    Sensor(Node* parent, const char* name, const Options& options = {})
        : TypedEntity<T>(parent, name, T{}, Role::Sensor, options, Quality::Unconfigured) {}

private:
    friend struct DriverAccess;

    bool ioWrite(float v, Quality q) override {
        if constexpr (std::is_same<T, bool>::value) {
            this->store(v != 0.0f, q);
            return true;
        } else if constexpr (std::is_arithmetic<T>::value) {
            this->store(static_cast<T>(v), q);
            return true;
        } else {
            return false;
        }
    }
    bool ioQuality(Quality q) override {
        this->storeQuality(q);
        return true;
    }
};

/// Target or configuration value. Persisted by default; remote writes are range-checked,
/// local writes are clamped to [min, max].
template <class T>
class Setpoint : public TypedEntity<T> {
public:
    Setpoint(Node* parent, const char* name, T initial, const Options& options = {})
        : TypedEntity<T>(parent, name, initial, Role::Setpoint, options) {}

    void set(const T& v) { this->store(this->clampToRange(v)); }
    Setpoint& operator=(const T& v) {
        set(v);
        return *this;
    }
};

/// Relay, valve or PWM value written by its owning unit. Goes to safeValue at boot,
/// on fault and at shutdown.
template <class T>
class Output : public TypedEntity<T> {
public:
    Output(Node* parent, const char* name, T safeValue, const Options& options = {})
        : TypedEntity<T>(parent, name, safeValue, Role::Output, options), safe_(safeValue) {}

    /// Writes from outside the owning task are refused and counted (ownerViolations()).
    void set(const T& v) { this->store(this->clampToRange(v), Quality::Good, TypedEntity<T>::Foreign::Reject); }
    Output& operator=(const T& v) {
        set(v);
        return *this;
    }

    T safeValue() const { return safe_; }
    /// Writes the safe value now; the unit may write again later.
    void forceSafe() { set(safe_); }
    /// Runtime: safe value for good (unit fault, watchdog, shutdown).
    void latchSafe() override { this->latch(safe_); }

private:
    bool ioRead(float& v) const override {
        if constexpr (std::is_arithmetic<T>::value) {
            v = static_cast<float>(this->get());
            return true;
        } else {
            return false;
        }
    }
    float ioSafe() const override {
        if constexpr (std::is_arithmetic<T>::value) return static_cast<float>(safe_);
        else return 0;
    }

    const T safe_;
};

/// Operating state of a unit, as an enum with display names (see PLC_ENUM_NAMES).
template <class E>
class Status : public TypedEntity<E> {
    static_assert(std::is_enum<E>::value, "Status<E> needs an enum type");
    static_assert(EnumNames<E>::defined, "declare display names with PLC_ENUM_NAMES(E, ...)");

public:
    Status(Node* parent, const char* name, E initial, const Options& options = {})
        : TypedEntity<E>(parent, name, initial, Role::Status, options) {}

    /// Writes from outside the owning task are refused and counted (ownerViolations()).
    void set(E v) { this->store(v, Quality::Good, TypedEntity<E>::Foreign::Reject); }
    Status& operator=(E v) {
        set(v);
        return *this;
    }
};

/// The only way to write a Sensor. Used by input drivers (and tests standing in for them).
struct DriverAccess {
    template <class T>
    static void write(Sensor<T>& s, const T& v, Quality q = Quality::Good) {
        s.store(v, q);
    }
    template <class T>
    static void setQuality(Sensor<T>& s, Quality q) {
        s.storeQuality(q);
    }

    // Untyped access for the binding layer. False if e has the wrong role or type.
    static bool write(EntityBase& e, float v, Quality q) { return e.ioWrite(v, q); }
    static bool setQuality(EntityBase& e, Quality q) { return e.ioQuality(q); }
    static bool readOutput(const EntityBase& e, float& v) { return e.ioRead(v); }
    static float safeValue(const EntityBase& e) { return e.ioSafe(); }
};

}  // namespace mplc
