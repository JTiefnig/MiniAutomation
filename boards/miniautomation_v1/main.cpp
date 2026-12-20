// MiniAutomation board v1: wires the drivers, creates the units and starts the PLC.
//
// Relays 6-8 run the mixing heating circuit (6 pump, 7 valve open, 8 valve close), its
// flow sensor is the first DS18B20 found and its return sensor is bound on the device.
// Relays 1-5 are switched by hand. These are only the default bindings; they can be changed on the running device (hold BOOT for 3 s or type
// "commission on" on the serial port, then use <root>/sys/commission/... or serial).
// Credentials come from config/myConfig.h until others are stored (console.h: set).

#include <Arduino.h>
#include <drivers/ds18b20.h>
#include <drivers/gpio.h>
#include <drivers/hc595.h>
#include <drivers/ssd1306.h>
#include <plc.h>

#include "../../config/myConfig.h"
#include "../../examples/mixing_heating/mixing_heating.h"
#include "manual_relay.h"
#include "pins.h"

#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""  // OTA stays off until config/myConfig.h defines one
#endif
#define VERSION "0.3.0"

using namespace std::chrono_literals;

namespace {

mplc::PLC plc{"plc"};
// Not "heating": that path held the old thermostat, whose stored mode "auto" would come
// back as "on" here.
MixingHeating heating{plc, "heating_circuit"};
ManualRelay relays[] = {{plc, "relay1", "Relay 1"}, {plc, "relay2", "Relay 2"}, {plc, "relay3", "Relay 3"},
                        {plc, "relay4", "Relay 4"}, {plc, "relay5", "Relay 5"}};
constexpr uint64_t kPumpBit = 5;        // relay 6
constexpr uint64_t kValveOpenBit = 6;   // relay 7
constexpr uint64_t kValveCloseBit = 7;  // relay 8
mplc::Diagnostics sys{plc, "sys"};
mplc::NetworkSettings net{plc, "net",
                          {WIFI_SSID, WIFI_PASSWORD, MQTT_SERVER, MQTT_PORT, MQTT_USER, MQTT_PASSWORD, OTA_PASSWORD,
                           CLIENT_ID, /*ntpServer*/ "", "CET-1CEST,M3.5.0,M10.5.0/3"}};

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
mplc::Ssd1306Display display{pins::kSda, pins::kScl};
mplc::Menu menu{plc, io, "MiniAutomation"};
mplc::UiService ui{menu, display};
bool running = false;

/// The UI task does not run after a failed start, so draw directly.
void fail(const char* what) {
    Serial.printf("[plc] start failed: %s\n", what);
    mplc::Screen s;
    snprintf(s.title, sizeof s.title, "Start failed");
    snprintf(s.row[1], sizeof s.row[1], "%.40s", what);
    if (display.begin()) display.draw(s);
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

/// BOOT: short = next, long = select, 3 s = commissioning on, 10 s = factory reset.
void pollBootButton() {
    using Event = mplc::Button::Event;
    static mplc::Button button;
    switch (button.update(digitalRead(pins::kBootButton) == LOW)) {
        case Event::None: break;
        case Event::Short: ui.key(mplc::Key::Down); break;
        case Event::Long: ui.key(mplc::Key::Enter); break;
        case Event::Hold3s:
            commissioning.enable();
            menu.notify("remote setup 10 min", 7000);
            break;
        case Event::Hold10s:
            Serial.println("[plc] factory reset");
            if (persistence.factoryReset()) restart();
            break;
    }
}

void reportConnection() {
    static bool wasUp = false;
    const bool up = network.bridge().connected();
    if (up != wasUp) menu.notify(up ? "MQTT connected" : "MQTT lost");
    wasUp = up;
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
    io.addDefault(heating.flow, "ds18b20", mplc::BindingManager::kFirstFound);
    io.addDefault(heating.pump, "hc595", kPumpBit);
    io.addDefault(heating.valveOpen, "hc595", kValveOpenBit);
    io.addDefault(heating.valveClose, "hc595", kValveCloseBit);
    uint64_t bit = 0;
    for (ManualRelay& r : relays) io.addDefault(r.relay, "hc595", bit++);

    heating.expose(mplc::Exposure{.ui = true});
    for (ManualRelay& r : relays) r.expose(mplc::Exposure{.ui = true});

    plc.addService(persistence, {"plc_store", 1, 4096, 0}, 500);  // first: restores values for the others
    plc.addService(io, {"plc_io", 2, 4096, 1}, 20);
    plc.addService(network, {"plc_net", 2, 8192, 0}, 20);
    plc.addService(ui, {"plc_ui", 1, 6144, 1}, 50);

    plc.every(heating, 200ms);  // valve pulse resolution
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

    reportConnection();

    static mplc::Millis lastStats = 0;
    const mplc::Millis t = mplc::now();
    if (t - lastStats >= 10000) {
        lastStats = t;
        printStats();
    }
}
