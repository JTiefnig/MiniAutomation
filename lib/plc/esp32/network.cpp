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

void Diagnostics::update(Runtime& runtime) {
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

NetworkService::NetworkService(Runtime& runtime, BindingManager& io, Commissioning& commissioning,
                               Diagnostics& diagnostics, const NetworkConfig& config)
    : runtime_(runtime),
      commissioning_(commissioning),
      diagnostics_(diagnostics),
      config_(config),
      bridge_(runtime, *this, config.bridge),
      ota_(runtime, io, config.bridge.deviceId, config.otaPassword) {
    bridge_.setCommandHandler("sys/commission", *this);
}

bool NetworkService::begin(Runtime&) {
    if (!bridge_.begin()) return false;
    ota_.begin();
    diagnostics_.resetReason = resetReasonText();
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(config_.bridge.deviceId);
    WiFi.setAutoReconnect(true);
    WiFi.begin(config_.wifiSsid, config_.wifiPassword);
    lastWifiAttempt_ = now();
    return true;
}

void NetworkService::poll() {
    pollWifi();
    if (wifiUp_ && !client_) startMqtt();

    const Millis t = now();
    if (t - lastDiagnostics_ >= kDiagnosticsPeriod) {
        lastDiagnostics_ = t;
        diagnostics_.update(runtime_);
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
        WiFi.begin(config_.wifiSsid, config_.wifiPassword);
    }
}

void NetworkService::startMqtt() {
    esp_mqtt_client_config_t c = {};
    c.host = config_.mqttHost;
    c.port = config_.mqttPort;
    c.client_id = config_.bridge.deviceId;
    c.username = config_.mqttUser;
    c.password = config_.mqttPassword;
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
