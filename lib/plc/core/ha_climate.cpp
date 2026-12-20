#include "ha_climate.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "ha_discovery.h"

namespace mplc {
namespace {

/// Jinja that maps through a dict: "{% set m = {'a':'b'} %}{{ m.get(value, 'x') }}".
/// reverse maps Home Assistant names back to ours. False if it does not fit.
bool mapTemplate(char* out, size_t len, HaMapList map, bool reverse, const char* fallback) {
    size_t n = 0;
    const auto add = [&](const char* s) {
        const size_t l = std::strlen(s);
        if (n + l >= len) return false;
        std::memcpy(out + n, s, l + 1);
        n += l;
        return true;
    };
    if (!add("{% set m = {")) return false;
    for (size_t i = 0; i < map.count; ++i) {
        const char* from = reverse ? map.items[i].ha : map.items[i].value;
        const char* to = reverse ? map.items[i].value : map.items[i].ha;
        if ((i && !add(",")) || !add("'") || !add(from) || !add("':'") || !add(to) || !add("'")) return false;
    }
    if (!add("} %}{{ m.get(value, '") || !add(fallback) || !add("') }}")) return false;
    return true;
}

}  // namespace

bool HaClimate::discovery(const char* statusTopic, const MqttBridgeConfig& device, char* topic, size_t topicLen,
                          char* payload, size_t payloadLen) const {
    if (modes_.count == 0 || !mode_.mqtt() || !target_.mqtt() || !current_.mqtt()) return false;
    if (action_ && !action_->mqtt()) return false;

    char own[MqttBridge::kMaxTopic], unit[MqttBridge::kMaxTopic], text[MqttBridge::kMaxTopic + 8];
    char object[96];
    if (path(own, sizeof own) >= sizeof own || parent()->path(unit, sizeof unit) >= sizeof unit) return false;
    if (!haConfigTopic("climate", own, device, topic, topicLen, object, sizeof object)) return false;

    char tmpl[320];
    JsonWriter w(payload, payloadLen);
    w.beginObject();
    haName(w, label_, unit);  // "heating circuit": the thermostat stands for the unit
    haUniqueId(w, device, object);

    mode_.path(text, sizeof text);
    w.string("mode_state_topic", text);
    if (!mapTemplate(tmpl, sizeof tmpl, modes_, false, modes_.items[0].ha)) return false;
    w.string("mode_state_template", tmpl);
    std::strcat(text, "/set");
    w.string("mode_command_topic", text);
    if (!mapTemplate(tmpl, sizeof tmpl, modes_, true, modes_.items[0].value)) return false;
    w.string("mode_command_template", tmpl);
    w.beginArray("modes");
    for (size_t i = 0; i < modes_.count; ++i) w.string(nullptr, modes_.items[i].ha);
    w.endArray();

    target_.path(text, sizeof text);
    w.string("temperature_state_topic", text);
    std::strcat(text, "/set");
    w.string("temperature_command_topic", text);
    current_.path(text, sizeof text);
    w.string("current_temperature_topic", text);
    if (action_) {
        action_->path(text, sizeof text);
        w.string("action_topic", text);
        if (!mapTemplate(tmpl, sizeof tmpl, actions_, false, "idle")) return false;
        w.string("action_template", tmpl);
    }

    const Options& o = target_.options();
    if (!std::isnan(o.min)) w.number("min_temp", o.min);
    if (!std::isnan(o.max)) w.number("max_temp", o.max);
    if (!std::isnan(o.step)) w.number("temp_step", o.step);
    if (o.unit && std::strcmp(o.unit, "°F") == 0) w.string("temperature_unit", "F");
    else w.string("temperature_unit", "C");
    w.number("precision", 0.1);

    w.beginArray("availability").beginObject().string("topic", statusTopic).endObject().endArray();
    haDevice(w, device);
    w.endObject();
    return w.ok();
}

}  // namespace mplc
