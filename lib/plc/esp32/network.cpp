#if defined(ESP_PLATFORM)

#include "network.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <mqtt_client.h>

namespace mplc {
namespace {

constexpr Millis kWifiRetry = 30000;
constexpr Millis kDiagnosticsPeriod = 5000;

const char* resetReasonText() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "power on";
        case ESP_RST_EXT: return "reset pin";
        case ESP_RST_SW: return "restart";
        case ESP_RST_PANIC: return "crash";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_BROWNOUT: return "brownout";
        default: return "other";
    }
}

}  // namespace

void Diagnostics::update(Runtime& runtime, const Persistence& persistence) {
    storageErrors = persistence.loadErrors() + persistence.saveErrors();
    uptime = now() / 1000;
    freeHeap = ESP.getFreeHeap();
    minFreeHeap = ESP.getMinFreeHeap();
    if (WiFi.status() == WL_CONNECTED) rssi = WiFi.RSSI();
    uint32_t over = 0, jitter = 0;
    bool fault = false;
    for (TaskClass c : {TaskClass::Fast, TaskClass::Normal, TaskClass::Slow}) {
        const ControlTask* t = runtime.task(c);
        if (!t) continue;
        over += t->overruns();
        if (t->maxJitter() > jitter) jitter = t->maxJitter();
        fault = fault || t->faulted();
        for (const ControlUnit* u : t->units()) fault = fault || u->faulted();
    }
    overruns = over;
    maxJitter = jitter;
    faulted = fault;
}

MqttBridgeConfig NetworkService::bridgeConfig(const char* deviceId, const char* deviceName, const char* version) {
    MqttBridgeConfig c;
    c.deviceId = deviceId;
    c.deviceName = deviceName;
    c.swVersion = version;
    return c;
}

NetworkService::NetworkService(Runtime& runtime, const NetworkSettings& settings, Commissioning& commissioning,
                               const Persistence& persistence, Diagnostics& diagnostics, const char* deviceName,
                               const char* version)
    : runtime_(runtime),
      settings_(settings),
      commissioning_(commissioning),
      persistence_(persistence),
      diagnostics_(diagnostics),
      bridge_(runtime, *this, bridgeConfig(deviceId_.c_str(), deviceName, version)),
      ota_(runtime, deviceId_.c_str(), otaPassword_.c_str()) {
    bridge_.setCommandHandler("sys/commission", *this);
}

bool NetworkService::begin(Runtime&) {
    deviceId_ = settings_.deviceId.get();
    wifiSsid_ = settings_.wifiSsid.get();
    wifiPassword_ = settings_.wifiPassword.get();
    mqttHost_ = settings_.mqttHost.get();
    mqttUser_ = settings_.mqttUser.get();
    mqttPassword_ = settings_.mqttPassword.get();
    otaPassword_ = settings_.otaPassword.get();
    ntpServer_ = settings_.ntpServer.get();

    if (!bridge_.begin()) return false;
    ota_.begin();
    diagnostics_.resetReason = resetReasonText();
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(deviceId_.c_str());
    WiFi.setAutoReconnect(true);
    WiFi.begin(wifiSsid_.c_str(), wifiPassword_.c_str());
    lastWifiAttempt_ = now();
    if (!ntpServer_.empty()) configTzTime(settings_.timezone.get().c_str(), ntpServer_.c_str());
    return true;
}

void NetworkService::poll() {
    pollWifi();
    if (wifiUp_ && !client_) startMqtt();

    const Millis t = now();
    if (t - lastDiagnostics_ >= kDiagnosticsPeriod) {
        lastDiagnostics_ = t;
        diagnostics_.update(runtime_, persistence_);
    }
    diagnostics_.commissioning = commissioning_.active();

    bridge_.poll();
    ota_.poll(wifiUp_, bridge_.connected());
}

void NetworkService::pollWifi() {
    const bool up = WiFi.status() == WL_CONNECTED;
    if (up != wifiUp_) {
        wifiUp_ = up;
        Serial.printf("[net] WiFi %s\n", up ? WiFi.localIP().toString().c_str() : "lost");
        lastWifiAttempt_ = now();
    }
    if (!up && now() - lastWifiAttempt_ >= kWifiRetry) {  // in case auto-reconnect gave up
        lastWifiAttempt_ = now();
        WiFi.disconnect();
        WiFi.begin(wifiSsid_.c_str(), wifiPassword_.c_str());
    }
}

void NetworkService::startMqtt() {
    esp_mqtt_client_config_t c = {};
    c.host = mqttHost_.c_str();
    c.port = settings_.mqttPort;
    c.client_id = deviceId_.c_str();
    c.username = mqttUser_.c_str();
    c.password = mqttPassword_.c_str();
    c.lwt_topic = bridge_.statusTopic();
    c.lwt_msg = "offline";
    c.lwt_qos = 1;
    c.lwt_retain = 1;
    c.keepalive = 30;
    c.network_timeout_ms = 5000;
    c.reconnect_timeout_ms = 5000;
    client_ = esp_mqtt_client_init(&c);  // reconnects by itself from here on
    if (!client_) return;
    esp_mqtt_client_register_event(client_, MQTT_EVENT_ANY, &NetworkService::onMqttEvent, this);
    esp_mqtt_client_start(client_);
}

void NetworkService::onMqttEvent(void* self, const char*, int32_t id, void* data) {
    NetworkService& n = *static_cast<NetworkService*>(self);
    const esp_mqtt_event_t& e = *static_cast<esp_mqtt_event_t*>(data);
    switch (id) {
        case MQTT_EVENT_CONNECTED:
            Serial.println("[net] MQTT connected");
            n.bridge_.onConnected();
            break;
        case MQTT_EVENT_DISCONNECTED:
            if (n.bridge_.connected()) Serial.println("[net] MQTT lost");
            n.bridge_.onDisconnected();
            break;
        case MQTT_EVENT_DATA:
            // Anything split over several events is far larger than a valid command.
            if (e.topic_len > 0 && e.data_len == e.total_data_len) {
                n.bridge_.onMessage(e.topic, e.topic_len, e.data, e.data_len, e.retain);
            }
            break;
        default: break;
    }
}

bool NetworkService::publish(const char* topic, const char* payload, uint8_t qos, bool retain) {
    return esp_mqtt_client_publish(client_, topic, payload, 0, qos, retain) >= 0;
}

bool NetworkService::subscribe(const char* topic, uint8_t qos) {
    return esp_mqtt_client_subscribe(client_, topic, qos) >= 0;
}

void NetworkService::onCommand(const char* name, const char* payload, char* reply, size_t len) {
    commissioning_.handle(name, payload, reply, len);
}

}  // namespace mplc

#endif
