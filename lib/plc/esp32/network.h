// Network service: WiFi, the esp-mqtt client, the MQTT bridge, OTA and diagnostics.
// Everything here may block; control tasks never wait for it.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/commissioning.h"
#include "../core/mqtt_bridge.h"
#include "../core/roles.h"
#include "ota.h"

struct esp_mqtt_client;

namespace mplc {

struct NetworkConfig {
    const char* wifiSsid;
    const char* wifiPassword;
    const char* mqttHost;
    uint16_t mqttPort;
    const char* mqttUser;
    const char* mqttPassword;
    const char* otaPassword;  ///< empty or nullptr: OTA off
    MqttBridgeConfig bridge;  ///< deviceId is also the MQTT client id and hostname
};

/// Device health under <root>/sys.
class Diagnostics : public Component {
public:
    using Component::Component;
    Variable<uint32_t> uptime{this, "uptime", 0, slow("s")};
    Variable<uint32_t> freeHeap{this, "free_heap", 0, slow("B")};
    Variable<uint32_t> minFreeHeap{this, "min_free_heap", 0, slow("B")};
    Variable<int> rssi{this, "rssi", 0, slow("dBm")};
    Variable<Text<16>> resetReason{this, "reset_reason", "", Options{.ha = true}};
    Variable<uint32_t> overruns{this, "overruns", 0, Options{.ha = true}};
    Variable<uint32_t> maxJitter{this, "max_jitter", 0, slow("ms")};
    Variable<bool> faulted{this, "faulted", false, Options{.ha = true}};
    Variable<bool> commissioning{this, "commissioning", false, Options{.mqtt = true}};

    void update(Runtime& runtime);

private:
    static Options slow(const char* unit) {
        Options o;
        o.unit = unit;
        o.ha = true;
        o.minIntervalMs = 30000;
        return o;
    }
};

class NetworkService : public Service, private MqttTransport, private MqttCommandHandler {
public:
    NetworkService(Runtime& runtime, BindingManager& io, Commissioning& commissioning, Diagnostics& diagnostics,
                   const NetworkConfig& config);

    bool begin(Runtime& runtime) override;
    void poll() override;

    bool wifiConnected() const { return wifiUp_; }
    const MqttBridge& bridge() const { return bridge_; }

private:
    bool publish(const char* topic, const char* payload, uint8_t qos, bool retain) override;
    bool subscribe(const char* topic, uint8_t qos) override;
    void onCommand(const char* name, const char* payload, char* reply, size_t len) override;
    static void onMqttEvent(void* self, const char* base, int32_t id, void* data);
    void pollWifi();
    void startMqtt();

    Runtime& runtime_;
    Commissioning& commissioning_;
    Diagnostics& diagnostics_;
    NetworkConfig config_;
    MqttBridge bridge_;
    OtaUpdater ota_;
    esp_mqtt_client* client_ = nullptr;
    std::atomic<bool> wifiUp_{false};
    Millis lastWifiAttempt_ = 0;
    Millis lastDiagnostics_ = 0;
};

}  // namespace mplc

#endif
