// Board demo units: the old lambda/demo tasks from main.cpp, ported to ControlUnits.
#pragma once

#include <plc.h>

#include <algorithm>
#include <string>

#include "core/application.h"

enum class BoilerMode { Off, Auto, Manual };
PLC_ENUM_NAMES(BoilerMode, "off", "auto", "manual")

/// Counter that climbs to 100 once per run (settable over MQTT), and a boiler mode
/// whose changes are reported on the display.
class DemoUnit : public mplc::ControlUnit {
public:
    DemoUnit(mplc::Node& parent, const char* name) : ControlUnit(parent, name) { watch(boiler); }

    mplc::Setpoint<int> counter{this, "counter", 97,
                                mplc::Options{.min = 0, .max = 100, .mqtt = true, .persist = false}};
    mplc::Setpoint<BoilerMode> boiler{this, "boiler", BoilerMode::Off,
                                      mplc::Options{.mqtt = true, .persist = false}};

    void execute() override {
        counter = std::min(counter + 1, 100);
        Application::inst().getGui().addMessage(
            {"Counter", MessageType::INFO, "Counter: " + std::to_string(counter.get()), 1000});
    }

    void onEvent(const mplc::Events&) override {
        char mode[16];
        boiler.encode(mode, sizeof mode);
        Application::inst().getGui().addMessage({"Boiler", MessageType::INFO, std::string("Boiler: ") + mode, 2000});
    }
};
