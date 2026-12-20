// Home Assistant entities built from several entities of a unit, published through MQTT
// discovery next to the plain ones. HaClimate makes a thermostat out of a mode, a target
// and a measured temperature, so Home Assistant offers the unit as a heating control:
//
//   static constexpr mplc::HaMap kModes[] = {{"off", "off"}, {"on", "heat"}};
//   mplc::HaClimate climate{this, "climate", mode, kModes, target, flow};
//
// The parts keep their own topics and their own discovery entries (if .ha is set);
// they need .mqtt (or .ha) so that their topics exist.
#pragma once

#include <cstddef>

#include "entity.h"
#include "mqtt_bridge.h"
#include "node.h"

namespace mplc {

/// One value as the unit names it, and as Home Assistant expects it.
struct HaMap {
    const char* value;
    const char* ha;
};

struct HaMapList {
    const HaMap* items = nullptr;
    size_t count = 0;
    constexpr HaMapList() = default;
    template <size_t N>
    constexpr HaMapList(const HaMap (&a)[N]) : items(a), count(N) {}
};

/// A Home Assistant entity made of several entities. Writes its own discovery message.
class HaGroup : public Node {
public:
    using Node::Node;
    const HaGroup* asHaGroup() const override { return this; }

    /// Like haDiscovery(): retained config topic and payload. False if it cannot be built.
    virtual bool discovery(const char* statusTopic, const MqttBridgeConfig& device, char* topic, size_t topicLen,
                           char* payload, size_t payloadLen) const = 0;
};

/// Home Assistant "climate" entity (thermostat card, voice assistants, scenes).
class HaClimate : public HaGroup {
public:
    /// mode: an enum Setpoint, modes maps its names to Home Assistant hvac modes
    /// (off, heat, cool, heat_cool, auto, dry, fan_only). target: the temperature to reach,
    /// its min, max, step and unit become the thermostat's. current: the measured value.
    HaClimate(Node* parent, const char* name, const EntityBase& mode, HaMapList modes, const EntityBase& target,
              const EntityBase& current, const char* label = nullptr)
        : HaGroup(parent, name), mode_(mode), modes_(modes), target_(target), current_(current), label_(label) {}

    /// Optional: what the device is doing now. actions maps the names of an enum entity to
    /// Home Assistant hvac actions (off, heating, idle, ...); unknown names show as idle.
    void setAction(const EntityBase& action, HaMapList actions) {
        action_ = &action;
        actions_ = actions;
    }

    bool discovery(const char* statusTopic, const MqttBridgeConfig& device, char* topic, size_t topicLen,
                   char* payload, size_t payloadLen) const override;

private:
    const EntityBase& mode_;
    HaMapList modes_;
    const EntityBase& target_;
    const EntityBase& current_;
    const char* label_;
    const EntityBase* action_ = nullptr;
    HaMapList actions_;
};

}  // namespace mplc
