// Enumerations and option structs shared by all entities.
#pragma once

#include <cstdint>
#include <limits>

namespace mplc {

/// How trustworthy a value is. Logic and safe-state rules test it.
enum class Quality : uint8_t {
    Good,          ///< fresh and valid
    Stale,         ///< valid once, but not updated within its expected interval
    Invalid,       ///< source failed (bus error, sensor missing, out of plausible range)
    Unconfigured,  ///< not bound to any hardware yet
};

/// The role an entity class stands for: who may write the value.
enum class Role : uint8_t { Variable, Sensor, Setpoint, Output, Status };

/// What remote interfaces (MQTT, UI) may do with an entity.
enum class Access : uint8_t {
    ReadOnly,   ///< published, never accepts remote writes
    ReadWrite,  ///< published and accepts /set
    WriteOnly,  ///< accepts writes, never published (secrets)
};

/// Coarse value type, for adapters that do not know T (HA discovery, UI widgets).
enum class ValueKind : uint8_t { Bool, Int, Float, Text, Enum, Other };

const char* toString(Quality q);
const char* toString(Role r);

/// Optional boolean: unset means "inherit from the node above, else the role default".
class Flag {
public:
    constexpr Flag() = default;
    constexpr Flag(bool on) : v_(on ? 1 : 0) {}  // NOLINT: implicit so `.mqtt = true` works
    constexpr bool isSet() const { return v_ >= 0; }
    constexpr bool get(bool fallback) const { return v_ < 0 ? fallback : v_ == 1; }

private:
    int8_t v_ = -1;
};

constexpr float kUnset = std::numeric_limits<float>::quiet_NaN();

/// Per-entity options. Use designated initialisers in declaration order and name the type:
///   Sensor<float> t{this, "t", Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
/// Naming the type matters: GCC 8 (the Arduino-ESP32 2.x toolchain) mis-checks a bare
/// `{.ha = true}` passed as a function argument when earlier members are skipped.
struct Options {
    const char* label = nullptr;  ///< display name; defaults to the entity name
    const char* unit = nullptr;   ///< unit of measurement, e.g. "°C"
    float min = kUnset;           ///< lower bound: remote writes below are rejected, local ones clamped
    float max = kUnset;           ///< upper bound
    float step = kUnset;          ///< UI / Home Assistant step
    float deadband = 0;           ///< numeric change smaller than this is not a change
    Flag mqtt{};                  ///< publish state; roles that accept writes also take /set
    Flag ha{};                    ///< Home Assistant discovery (implies mqtt)
    Flag persist{};               ///< store in NVS (default on for Setpoint)
    Flag ui{};                    ///< show in the local menu
    bool secret = false;          ///< never published or logged, masked in UI
    const char* key = nullptr;    ///< NVS key, at most 15 characters; default is a hash of the path
    uint32_t minIntervalMs = 1000;  ///< minimum time between MQTT publishes
    uint32_t heartbeatMs = 0;       ///< republish unchanged value at this interval, 0 = off
    bool retain = true;             ///< retain the state topic
    uint8_t qos = 0;                ///< publish QoS
};

/// Defaults a node sets for the entities below it: `ctrl.expose(Exposure{.mqtt = true, .ha = true})`.
struct Exposure {
    Flag mqtt{};
    Flag ha{};
    Flag persist{};
    Flag ui{};
};

}  // namespace mplc
