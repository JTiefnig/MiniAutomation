// Temporary bridge between the new entity tree and the old MqttClient (Phase 2 only;
// Phase 3 replaces both with the esp-mqtt bridge).
//
// Topics: <deviceId>/<plc path>, e.g. esp32/plc/heating/target, commands on .../set.
// Publishes an entity when its version changed (rate-limited by minIntervalMs), on
// heartbeat, and everything again after a reconnect. Secrets are never published.
#pragma once

#include <plc.h>

#include <vector>

#include "../communication/mqtt/mqtt_client.h"
#include "../communication/mqtt/mqtt_interface.h"

class LegacyMqttAdapter : public MqttInterface {
public:
    /// Create after runtime.start(): it reads the frozen registry.
    LegacyMqttAdapter(MqttClient& client, mplc::Runtime& runtime);

    std::string getTopic() const override { return runtime_.name(); }
    bool processMessage(MqttMsg& msg) override;
    void publishState() override;

    /// Call from the network loop (Arduino loop()).
    void poll();

    uint32_t rejectedWrites() const { return rejected_; }

private:
    MqttClient& client_;
    mplc::Runtime& runtime_;
    std::vector<uint32_t> seen_;
    std::vector<mplc::Millis> lastPublish_;
    std::vector<bool> published_;
    bool wasConnected_ = false;
    uint32_t rejected_ = 0;
};
