#include "mqtt_adapter.h"

#include <Arduino.h>

LegacyMqttAdapter::LegacyMqttAdapter(MqttClient& client, mplc::Runtime& runtime)
    : MqttInterface(client),
      client_(client),
      runtime_(runtime),
      seen_(runtime.registry().size(), 0),
      lastPublish_(runtime.registry().size(), 0),
      published_(runtime.registry().size(), false) {}

bool LegacyMqttAdapter::processMessage(MqttMsg& msg) {
    const std::vector<std::string> tokens = msg.getTopicPath();
    // [<root>, ..., <entity>, "set"]
    if (tokens.size() < 3 || tokens.front() != runtime_.name() || tokens.back() != "set") return false;

    std::string path;
    for (size_t i = 0; i + 1 < tokens.size(); ++i) {
        if (i) path += '/';
        path += tokens[i];
    }
    mplc::EntityBase* e = runtime_.registry().find(path.c_str());
    if (!e || !e->mqtt()) return false;

    const std::string payload = msg.getPayload();
    const mplc::WriteResult r = e->submit(payload.c_str());
    if (r != mplc::WriteResult::Ok) {
        ++rejected_;
        Serial.printf("MQTT write to %s rejected: %s\n", path.c_str(), mplc::toString(r));
    }
    return true;
}

void LegacyMqttAdapter::publishState() { std::fill(published_.begin(), published_.end(), false); }

void LegacyMqttAdapter::poll() {
    const bool connected = client_.getStatus() == MqttClient::CONNECTED;
    if (connected && !wasConnected_) publishState();  // republish everything after (re)connect
    wasConnected_ = connected;
    if (!connected) return;

    const mplc::Registry& reg = runtime_.registry();
    const mplc::Millis t = mplc::now();
    for (size_t i = 0; i < reg.size(); ++i) {
        mplc::EntityBase& e = reg.at(i);
        if (!e.mqtt() || e.isSecret()) continue;

        const mplc::Options& o = e.options();
        const uint32_t v = e.version();
        const bool changed = !published_[i] || v != seen_[i];
        const bool heartbeat = o.heartbeatMs != 0 && t - lastPublish_[i] >= o.heartbeatMs;
        if (!changed && !heartbeat) continue;
        if (published_[i] && t - lastPublish_[i] < o.minIntervalMs) continue;

        char buf[64];
        if (!e.encode(buf, sizeof buf)) continue;
        MqttMsg msg{std::string(buf)};
        for (const mplc::Node* n = &e; n && n->parent(); n = n->parent()) msg.addTopicToken(n->name());
        pushMessage(msg);  // prepends the root name; the client prepends the device id

        seen_[i] = v;
        lastPublish_[i] = t;
        published_[i] = true;
    }
}
