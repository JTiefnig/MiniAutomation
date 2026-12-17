//
//  Mini Automation
//  Author:  Johannes Tiefnig
//
//  Phase 2 firmware: control logic runs on the new runtime (lib/plc); MQTT, the
//  display and the hardware handlers are still the old ones, bridged by src/legacy.
//

#include <Arduino.h>
#include <plc.h>

#include "../config/config.h"
#include "../examples/heating/heating_controller.h"
#include "core/application.h"
#include "demo_units.h"
#include "hardware/outputs/binary/binary_handler.h"
#include "legacy/legacy_io.h"
#include "legacy/mqtt_adapter.h"

#define VERSION "0.1.0"

using namespace std::chrono_literals;

namespace {

constexpr uint8_t kManualRelays = 7;     // relays 1..7 stay directly switchable over MQTT
constexpr uint8_t kHeatingRelayPin = 7;  // relay 8 is driven by the heating controller
constexpr size_t kMaxTempSensors = 8;
constexpr mplc::Millis kStatsPeriod = 10000;

mplc::PLC plc{"plc"};
HeatingController heating{plc, "heating"};
DemoUnit demo{plc, "demo"};
mplc::Component sensors{plc, "sensors"};

char sensorNames[kMaxTempSensors][8];
LegacyIo* io = nullptr;
LegacyMqttAdapter* mqtt = nullptr;

void printStats() {
    mplc::ControlTask* t = plc.task(mplc::TaskClass::Normal);
    if (!t) return;
    Serial.printf("[plc] normal: base %u ms, cycles %u, exec avg %.1f max %u ms, jitter max %u ms, "
                  "overruns %u, heating %s, faulted %d\n",
                  t->basePeriod(), t->stats().runs(), t->stats().average(), t->stats().max(), t->maxJitter(),
                  t->overruns(), heating.heating.get() ? "on" : "off", t->faulted());
}

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.println("MPLC Booting");
    Serial.println(VERSION);

    Application& app = Application::inst();
    app.init();

    for (uint8_t i = 1; i <= kManualRelays; i++) {
        BinaryOutputHandler::inst().CreateEntity(std::to_string(i), i - 1);
    }

    // Temporary hardware binding (Phase 3 replaces it with drivers and NVS bindings):
    // every DS18B20 becomes plc/sensors/tempN; the first one also feeds the heating.
    TemperatureSensorHandler& temps = app.getTemperatureSensorHandler();
    io = new LegacyIo(temps);
    io->bindOutput(heating.heating, kHeatingRelayPin);
    if (temps.count() > 0) io->bindSensor(heating.temperature, 0);
    for (size_t i = 0; i < temps.count() && i < kMaxTempSensors; i++) {
        snprintf(sensorNames[i], sizeof sensorNames[i], "temp%u", static_cast<unsigned>(i + 1));
        auto* s = new mplc::Sensor<float>(&sensors, sensorNames[i],
                                          mplc::Options{.unit = "°C", .deadband = 0.1f, .mqtt = true});
        io->bindSensor(*s, static_cast<uint8_t>(i));
    }
    io->applyOutputs();  // outputs at their safe values before the first scan

    plc.every(heating, 500ms);
    plc.every(demo, 1000ms);

    mplc::FreezeError err;
    if (!plc.start(&err)) {
        char path[64] = "?";
        if (err.node) err.node->path(path, sizeof path);
        Serial.printf("PLC start failed: %s at %s\n", mplc::toString(err.code), path);
        app.getGui().addMessage({"PLC", MessageType::ERROR, "PLC start failed", 60000});
        return;
    }
    mqtt = new LegacyMqttAdapter(app.getMqttClient(), plc);
    io->start();

    Serial.println("MPLC Booted");
}

void loop() {
    Application::inst().getMqttClient().loop();
    if (mqtt) mqtt->poll();

    static mplc::Millis nextStats = kStatsPeriod;
    if (static_cast<int32_t>(mplc::now() - nextStats) >= 0) {
        nextStats += kStatsPeriod;
        printStats();
    }
    delay(1);  // yield to lower-priority tasks on this core
}
