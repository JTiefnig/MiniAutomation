#include "ha_discovery.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "json.h"

namespace mplc {
namespace {

const char* component(const EntityBase& e) {
    const bool writable = e.role() == Role::Setpoint;
    switch (e.kind()) {
        case ValueKind::Bool: return writable ? "switch" : "binary_sensor";
        case ValueKind::Int:
        case ValueKind::Float: return writable ? "number" : "sensor";
        case ValueKind::Enum: return writable ? "select" : "sensor";
        case ValueKind::Text: return writable ? "text" : "sensor";
        case ValueKind::Other: break;
    }
    return nullptr;
}

/// Device class for units Home Assistant knows unambiguously.
const char* deviceClass(const char* unit) {
    static const char* const kMap[][2] = {{"°C", "temperature"}, {"°F", "temperature"}, {"W", "power"},
                                          {"kW", "power"},       {"kWh", "energy"},     {"V", "voltage"},
                                          {"A", "current"},      {"bar", "pressure"},   {"hPa", "pressure"},
                                          {"dBm", "signal_strength"}};
    for (const auto& m : kMap) {
        if (std::strcmp(m[0], unit) == 0) return m[1];
    }
    return nullptr;
}

}  // namespace

bool haConfigTopic(const char* comp, const char* path, const MqttBridgeConfig& device, char* topic,
                   size_t topicLen, char* object, size_t objectLen) {
    const char* rel = std::strchr(path, '/');
    rel = rel ? rel + 1 : path;
    if (std::strlen(rel) >= objectLen) return false;
    std::strcpy(object, rel);
    for (char* c = object; *c; ++c) {
        if (*c == '/') *c = '_';
    }
    const int n = std::snprintf(topic, topicLen, "%s/%s/%s/%s/config", device.discoveryPrefix, comp, device.deviceId,
                                object);
    return n >= 0 && static_cast<size_t>(n) < topicLen;
}

void haName(JsonWriter& w, const char* label, const char* path) {
    // "heating target" rather than just "target": the group gives the name its meaning.
    if (label) {
        w.string("name", label);
        return;
    }
    const char* rel = std::strchr(path, '/');
    char text[MqttBridge::kMaxTopic];
    std::snprintf(text, sizeof text, "%s", rel ? rel + 1 : path);
    for (char* c = text; *c; ++c) {
        if (*c == '/' || *c == '_') *c = ' ';
    }
    w.string("name", text);
}

void haUniqueId(JsonWriter& w, const MqttBridgeConfig& device, const char* object) {
    char text[MqttBridge::kMaxTopic + 16];
    std::snprintf(text, sizeof text, "%s_%s", device.deviceId, object);
    w.string("unique_id", text);
}

void haDevice(JsonWriter& w, const MqttBridgeConfig& device) {
    w.beginObject("device").beginArray("identifiers").string(nullptr, device.deviceId).endArray();
    w.string("name", device.deviceName).string("manufacturer", "MiniAutomation");
    w.string("sw_version", device.swVersion).endObject();
}

bool haDiscovery(const EntityBase& e, const char* path, const char* statusTopic, const MqttBridgeConfig& device,
                 char* topic, size_t topicLen, char* payload, size_t payloadLen) {
    const char* comp = component(e);
    if (!comp) return false;

    char object[96];
    if (!haConfigTopic(comp, path, device, topic, topicLen, object, sizeof object)) return false;

    char text[MqttBridge::kMaxTopic + 16];
    const Options& o = e.options();
    const bool numeric = e.kind() == ValueKind::Int || e.kind() == ValueKind::Float;

    JsonWriter w(payload, payloadLen);
    w.beginObject();
    haName(w, o.label, path);
    haUniqueId(w, device, object);
    w.string("state_topic", path);
    if (e.acceptsRemoteWrites()) {
        std::snprintf(text, sizeof text, "%s/set", path);
        w.string("command_topic", text);
    }
    if (o.unit && numeric) {
        w.string("unit_of_measurement", o.unit);
        if (const char* dc = deviceClass(o.unit)) w.string("device_class", dc);
    }
    if (numeric && e.role() == Role::Setpoint) {
        if (!std::isnan(o.min)) w.number("min", o.min);
        if (!std::isnan(o.max)) w.number("max", o.max);
        w.number("step", !std::isnan(o.step) ? o.step : e.kind() == ValueKind::Int ? 1.0 : 0.1);
        w.string("mode", "box");
    } else if (numeric) {
        w.string("state_class", "measurement");
    }
    if (e.kind() == ValueKind::Enum) {
        size_t count = 0;
        const char* const* names = e.enumNames(count);
        if (e.role() != Role::Setpoint) w.string("device_class", "enum");
        w.beginArray("options");
        for (size_t i = 0; i < count; ++i) w.string(nullptr, names[i]);
        w.endArray();
    }
    if (e.role() == Role::Variable) w.string("entity_category", "diagnostic");

    w.beginArray("availability").beginObject().string("topic", statusTopic).endObject();
    if (e.role() == Role::Sensor) {
        std::snprintf(text, sizeof text, "%s/quality", path);
        w.beginObject().string("topic", text).string("payload_available", "good");
        w.string("value_template", "{{ 'good' if value == 'good' else 'offline' }}").endObject();
    }
    w.endArray().string("availability_mode", "all");

    haDevice(w, device);
    w.endObject();
    return w.ok();
}

}  // namespace mplc
