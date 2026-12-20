// MiniAutomation board v1: wires the drivers, creates the units and starts the PLC.
//
// Relay 8 is the heating, relays 1-7 are switched by hand. These are only the default
// bindings; they can be changed on the running device (hold BOOT for 3 s or type
// "commission on" on the serial port, then use <root>/sys/commission/... or serial).
// Credentials come from config/myConfig.h until others are stored (console.h: set).

#include <Arduino.h>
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
mplc::NetworkSettings net{plc, "net",
                          {WIFI_SSID, WIFI_PASSWORD, MQTT_SERVER, MQTT_PORT, MQTT_USER, MQTT_PASSWORD, OTA_PASSWORD,
                           CLIENT_ID}};

mplc::PinGuard pinGuard;
mplc::Ds18b20Driver temperatureDriver{pins::kOneWire};
mplc::Hc595Driver relayDriver{pins::kShiftData, pins::kShiftClock, pins::kShiftLatch, pins::kShiftChips};
mplc::GpioDriver gpioDriver{pinGuard};
mplc::NvsStore store;
mplc::Persistence persistence{store};
mplc::BindingManager io{store};
mplc::Commissioning commissioning{io};
mplc::Console console{plc, commissioning, persistence};

mplc::NetworkService network{plc, net, commissioning, persistence, sys, "MiniAutomation", VERSION};
MiniGUI* gui = nullptr;
bool running = false;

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
                  ESP.getFreeHeap(), ESP.getMinFreeHeap(), network.bridge().connected() ? "up" : "down",
                  network.bridge().published(), network.bridge().rejected());
}

/// Outputs safe, settings saved, then reboot.
[[noreturn]] void restart() {
    plc.stop();
    delay(200);
    ESP.restart();
    for (;;) {}
}

void runSerialLine(char* line) {
    static char reply[1024];
    const mplc::Console::Action action = console.handle(line, reply, sizeof reply);
    Serial.println(reply);
    if (action == mplc::Console::Action::Restart) restart();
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

/// BOOT held for 3 s: commissioning on. Held for 10 s: factory reset.
void pollBootButton() {
    static mplc::Millis pressedAt = 0;
    static int step = 0;
    if (digitalRead(pins::kBootButton) == HIGH) {
        pressedAt = 0;
        step = 0;
        return;
    }
    const mplc::Millis t = mplc::now();
    if (pressedAt == 0) pressedAt = t;
    if (step == 0 && t - pressedAt >= 3000) {
        step = 1;
        commissioning.enable();
        gui->addMessage({"Commission", MessageType::INFO, "Commissioning on\nHold: factory reset", 7000});
    } else if (step == 1 && t - pressedAt >= 10000) {
        step = 2;
        Serial.println("[plc] factory reset");
        if (persistence.factoryReset()) restart();
    }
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
                     std::string("WiFi ") + (network.wifiConnected() ? "ok" : "--") + "  MQTT " +
                         (network.bridge().connected() ? "ok" : "--"),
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

    plc.addService(persistence, {"plc_store", 1, 4096, 0}, 500);  // first: restores values for the others
    plc.addService(io, {"plc_io", 2, 4096, 1}, 20);
    plc.addService(network, {"plc_net", 2, 8192, 0}, 20);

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
