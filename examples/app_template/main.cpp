// Template for a new device. Copy it to boards/<your_board>/main.cpp, point src_dir in
// platformio.ini there, and adapt the parts marked TODO. A complete board with display,
// relays and factory reset is boards/miniautomation_v1.

#include <Arduino.h>
#include <drivers/gpio.h>
#include <plc.h>

#include "../../config/myConfig.h"
#include "../staircase_light/staircase_light.h"  // TODO: your control units

using namespace std::chrono_literals;

// The tree. The root name is also the MQTT root: plc/light/on_time, plc/light/on_time/set.
static mplc::PLC plc{"plc"};
static StaircaseLight light{plc, "light"};
static mplc::Diagnostics sys{plc, "sys"};
static mplc::NetworkSettings net{plc, "net",
                                 {WIFI_SSID, WIFI_PASSWORD, MQTT_SERVER, MQTT_PORT, MQTT_USER, MQTT_PASSWORD,
                                  /*otaPassword*/ "", CLIENT_ID, /*ntpServer*/ "", "UTC0"}};

// Hardware and services.
static mplc::PinGuard pins;
static mplc::GpioDriver gpio{pins};
static mplc::NvsStore store;
static mplc::Persistence persistence{store};
static mplc::BindingManager io{store};
static mplc::Commissioning commissioning{io};
static mplc::NetworkService network{plc, net, commissioning, persistence, sys, "My device", "1.0.0"};

void setup() {
    Serial.begin(115200);

    io.addDriver(gpio);
    io.addDefault(light.button, "gpio", 25);  // TODO: your default pins; changeable on the device
    io.addDefault(light.light, "gpio", 26);

    plc.addService(persistence, {"plc_store", 1, 4096, 0}, 500);  // first: the others need its values
    plc.addService(io, {"plc_io", 2, 4096, 1}, 20);
    plc.addService(network, {"plc_net", 2, 8192, 0}, 20);

    plc.onEvents(light, mplc::TaskClass::Fast);  // TODO: or plc.every(unit, 500ms)

    mplc::FreezeError err;
    if (!plc.start(&err)) Serial.printf("start failed: %s\n", mplc::toString(err.code));
}

void loop() { delay(1000); }
