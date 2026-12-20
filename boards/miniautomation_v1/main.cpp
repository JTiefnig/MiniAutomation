// MiniAutomation board v1: wires the drivers, creates the units and starts the PLC.
//
// Relay 8 is the heating, relays 1-7 are switched by hand. These are only the default
// bindings; they can be changed on the running device (hold BOOT for 3 s or type
// "commission on" on the serial port, then use <root>/sys/commission/... or serial).

#include <Arduino.h>
#include <Preferences.h>
#include <drivers/ds18b20.h>
#include <drivers/gpio.h>
#include <drivers/hc595.h>
#include <plc.h>

#include "../../config/myConfig.h"
#include "../../examples/heating/heating_controller.h"
#include "manual_relay.h"
#include "mini_gui.h"
#include "pins.h"

#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""  // OTA stays off until config/myConfig.h defines one
#endif
#define VERSION "0.2.0"

using namespace std::chrono_literals;

namespace {

mplc::PLC plc{"plc"};
HeatingController heating{plc, "heating"};
ManualRelay relays[] = {{plc, "relay1", "Relay 1"}, {plc, "relay2", "Relay 2"}, {plc, "relay3", "Relay 3"},
                        {plc, "relay4", "Relay 4"}, {plc, "relay5", "Relay 5"}, {plc, "relay6", "Relay 6"},
                        {plc, "relay7", "Relay 7"}};
constexpr uint64_t kHeatingBit = 7;
mplc::Diagnostics sys{plc, "sys"};

mplc::PinGuard pinGuard;
mplc::Ds18b20Driver temperatureDriver{pins::kOneWire};
mplc::Hc595Driver relayDriver{pins::kShiftData, pins::kShiftClock, pins::kShiftLatch, pins::kShiftChips};
mplc::GpioDriver gpioDriver{pinGuard};
mplc::NvsStore store;
mplc::BindingManager io{store};
mplc::Commissioning commissioning{io};

mplc::NetworkService* network = nullptr;
MiniGUI* gui = nullptr;
bool running = false;

/// Credential from NVS namespace "mplc", else the compile-time value. Lives forever.
const char* credential(Preferences& p, const char* key, const char* fallback) {
    return strdup(p.isKey(key) ? p.getString(key).c_str() : fallback);
}

mplc::NetworkConfig loadNetworkConfig() {
    Preferences p;
    p.begin("mplc", false);
    mplc::NetworkConfig c;
    c.wifiSsid = credential(p, "wifi_ssid", WIFI_SSID);
    c.wifiPassword = credential(p, "wifi_password", WIFI_PASSWORD);
    c.mqttHost = credential(p, "mqtt_server", MQTT_SERVER);
    c.mqttPort = static_cast<uint16_t>(p.isKey("mqtt_port") ? p.getUInt("mqtt_port") : MQTT_PORT);
    c.mqttUser = credential(p, "mqtt_user", MQTT_USER);
    c.mqttPassword = credential(p, "mqtt_password", MQTT_PASSWORD);
    c.otaPassword = OTA_PASSWORD;
    c.bridge.deviceId = credential(p, "client_id", CLIENT_ID);
    c.bridge.deviceName = "MiniAutomation";
    c.bridge.swVersion = VERSION;
    p.end();
    return c;
}

void guiTask(void*) {
    for (;;) gui->loop();
}

void fail(const char* what) {
    Serial.printf("[plc] start failed: %s\n", what);
    gui->addMessage({"PLC", MessageType::ERROR, std::string("Start failed\n") + what, 60000});
}

void printStats() {
    const mplc::ControlTask* t = plc.task(mplc::TaskClass::Normal);
    Serial.printf("[plc] cycles %u, exec max %u ms, jitter max %u ms, overruns %u, faulted %d, "
                  "heap %u (min %u), mqtt %s, published %u, rejected %u\n",
                  t->stats().runs(), t->stats().max(), t->maxJitter(), t->overruns(), t->faulted(),
                  ESP.getFreeHeap(), ESP.getMinFreeHeap(), network->bridge().connected() ? "up" : "down",
                  network->bridge().published(), network->bridge().rejected());
}

/// "commission on | off | list [n] | scan <driver> | bind ... | unbind ..."
void runSerialLine(char* line) {
    constexpr const char* kPrefix = "commission ";
    if (strncmp(line, kPrefix, strlen(kPrefix)) != 0) return;
    char* command = line + strlen(kPrefix);
    if (strcmp(command, "on") == 0) {
        commissioning.enable();
        Serial.println("commissioning on for 10 minutes");
        return;
    }
    if (strcmp(command, "off") == 0) {
        commissioning.disable();
        Serial.println("commissioning off");
        return;
    }
    char* payload = strchr(command, ' ');
    if (payload) *payload++ = '\0';
    static char reply[1024];
    commissioning.handle(command, payload ? payload : "", reply, sizeof reply);
    Serial.println(reply);
}

void pollSerial() {
    static char line[160];
    static size_t n = 0;
    while (Serial.available()) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\n' || c == '\r') {
            line[n] = '\0';
            if (n) runSerialLine(line);
            n = 0;
        } else if (n + 1 < sizeof line) {
            line[n++] = c;
        }
    }
}

void pollBootButton() {
    static mplc::Millis pressedAt = 0;
    static bool handled = false;
    if (digitalRead(pins::kBootButton) == HIGH) {
        pressedAt = 0;
        handled = false;
        return;
    }
    const mplc::Millis t = mplc::now();
    if (pressedAt == 0) pressedAt = t;
    if (handled || t - pressedAt < 3000) return;
    handled = true;
    commissioning.enable();
    gui->addMessage({"Commission", MessageType::INFO, "Commissioning on\nfor 10 minutes", 5000});
}

void showStatus() {
    char text[96];
    if (heating.temperature.quality() == mplc::Quality::Good) {
        snprintf(text, sizeof text, "Temp %.1f -> %.1f C\nHeating %s", heating.temperature.get(),
                 heating.target.get(), heating.heating.get() ? "ON" : "off");
    } else {
        snprintf(text, sizeof text, "Temp %s\nHeating %s", mplc::toString(heating.temperature.quality()),
                 heating.heating.get() ? "ON" : "off");
    }
    gui->addMessage({"Status", MessageType::INFO, text, 1500});
    gui->addMessage({"Net", MessageType::INFO,
                     std::string("WiFi ") + (network->wifiConnected() ? "ok" : "--") + "  MQTT " +
                         (network->bridge().connected() ? "ok" : "--"),
                     1500});
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.printf("\nMiniAutomation %s\n", VERSION);
    pinMode(pins::kBootButton, INPUT_PULLUP);

    for (uint8_t p : {pins::kShiftData, pins::kShiftClock, pins::kShiftLatch, pins::kOneWire, pins::kSda, pins::kScl,
                      pins::kBootButton, pins::kSerialTx, pins::kSerialRx}) {
        pinGuard.reserve(p);
    }
    io.addDriver(relayDriver);  // first: its begin() switches all relays off
    io.addDriver(temperatureDriver);
    io.addDriver(gpioDriver);
    io.addDefault(heating.temperature, "ds18b20", mplc::BindingManager::kFirstFound);
    io.addDefault(heating.heating, "hc595", kHeatingBit);
    uint64_t bit = 0;
    for (ManualRelay& r : relays) io.addDefault(r.relay, "hc595", bit++);

    gui = new MiniGUI();
    gui->init();
    xTaskCreatePinnedToCore(guiTask, "gui", 8000, nullptr, 1, nullptr, 1);

    network = new mplc::NetworkService(plc, io, commissioning, sys, loadNetworkConfig());
    plc.addService(io, {"plc_io", 2, 4096, 1}, 20);
    plc.addService(*network, {"plc_net", 2, 8192, 0}, 20);

    plc.every(heating, 500ms);
    plc.configure(mplc::TaskClass::Fast, {50, {"plc_fast", 5, 4096, 1}});  // relays react within 50 ms
    for (ManualRelay& r : relays) plc.onEvents(r, mplc::TaskClass::Fast);

    mplc::FreezeError err;
    if (!plc.start(&err)) {
        char path[64] = "hardware or network setup";
        if (err.node) err.node->path(path, sizeof path);
        fail(path);
        return;
    }
    running = true;
    Serial.println("[plc] running");
}

void loop() {
    delay(20);
    if (!running) return;  // start failed: no control task runs, the display says why
    pollSerial();
    pollBootButton();

    static mplc::Millis lastStatus = 0, lastStats = 0;
    const mplc::Millis t = mplc::now();
    if (t - lastStatus >= 1000) {
        lastStatus = t;
        showStatus();
    }
    if (t - lastStats >= 10000) {
        lastStats = t;
        printStats();
    }
}
