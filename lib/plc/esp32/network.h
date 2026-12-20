// Network service: WiFi, the esp-mqtt client, the MQTT bridge, OTA and diagnostics.
// Everything here may block; control tasks never wait for it.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/commissioning.h"
#include "../core/mqtt_bridge.h"
#include "../core/persistence.h"
#include "../core/roles.h"
#include "ota.h"

struct esp_mqtt_client;

namespace mplc {

/// Values used until others are stored, normally from config/myConfig.h.
struct NetworkDefaults {
    const char* wifiSsid;
    const char* wifiPassword;
    const char* mqttHost;
    uint16_t mqttPort;
    const char* mqttUser;
    const char* mqttPassword;
    const char* otaPassword;  ///< empty: OTA off
    const char* deviceId;     ///< MQTT client id, hostname and Home Assistant device id
    const char* ntpServer;    ///< empty: no time of day, mplc::timeOfDay() stays invalid
    const char* timezone;     ///< POSIX form, e.g. "CET-1CEST,M3.5.0,M10.5.0/3"
};

/// Connection settings under <root>/net. Persisted, never on MQTT; change them on the
/// serial console ("set plc/net/wifi_password ..."). They take effect after a restart.
class NetworkSettings : public Component {
public:
    NetworkSettings(Node& parent, const char* name, const NetworkDefaults& d)
        : Component(parent, name),
          wifiSsid{this, "wifi_ssid", d.wifiSsid, local()},
          wifiPassword{this, "wifi_password", d.wifiPassword, secretValue()},
          mqttHost{this, "mqtt_host", d.mqttHost, local()},
          mqttPort{this, "mqtt_port", d.mqttPort, local()},
          mqttUser{this, "mqtt_user", d.mqttUser, secretValue()},
          mqttPassword{this, "mqtt_password", d.mqttPassword, secretValue()},
          otaPassword{this, "ota_password", d.otaPassword, secretValue()},
          deviceId{this, "device_id", d.deviceId, local()},
          ntpServer{this, "ntp_server", d.ntpServer, local()},
          timezone{this, "timezone", d.timezone, local()} {}

    Setpoint<Text<32>> wifiSsid;
    Setpoint<Text<64>> wifiPassword;
    Setpoint<Text<64>> mqttHost;
    Setpoint<uint16_t> mqttPort;
    Setpoint<Text<64>> mqttUser;
    Setpoint<Text<64>> mqttPassword;
    Setpoint<Text<64>> otaPassword;
    Setpoint<Text<24>> deviceId;
    Setpoint<Text<64>> ntpServer;
    Setpoint<Text<48>> timezone;

private:
    static Options local() {
        Options o;
        o.mqtt = false;
        o.ha = false;
        return o;
    }
    static Options secretValue() {
        Options o = local();
        o.secret = true;
        return o;
    }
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
    Variable<uint32_t> storageErrors{this, "storage_errors", 0, Options{.mqtt = true}};
    Variable<bool> commissioning{this, "commissioning", false, Options{.mqtt = true}};

    void update(Runtime& runtime, const Persistence& persistence);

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
    /// Reads the settings once, in begin(): add the Persistence service first.
    NetworkService(Runtime& runtime, const NetworkSettings& settings, Commissioning& commissioning,
                   const Persistence& persistence, Diagnostics& diagnostics, const char* deviceName,
                   const char* version);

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

    static MqttBridgeConfig bridgeConfig(const char* deviceId, const char* deviceName, const char* version);

    Runtime& runtime_;
    const NetworkSettings& settings_;
    Commissioning& commissioning_;
    const Persistence& persistence_;
    Diagnostics& diagnostics_;
    // Copies with a fixed address: the MQTT client, bridge and OTA keep pointers to them.
    Text<24> deviceId_;
    Text<32> wifiSsid_;
    Text<64> wifiPassword_, mqttHost_, mqttUser_, mqttPassword_, otaPassword_, ntpServer_;
    MqttBridge bridge_;
    OtaUpdater ota_;
    esp_mqtt_client* client_ = nullptr;
    std::atomic<bool> wifiUp_{false};
    Millis lastWifiAttempt_ = 0;
    Millis lastDiagnostics_ = 0;
};

}  // namespace mplc

#endif
