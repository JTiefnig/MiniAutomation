// HeatingController: hysteresis thermostat, the acceptance demonstrator.
// Board-independent: core API only, no pins, no Arduino includes.
//
//   off   relay off
//   auto  relay on below target - hysteresis, off above target + hysteresis;
//         off while the temperature reading is not Good
//   heat  relay on (manual)
#pragma once

#include <plc_core.h>

enum class HeatingMode { Off, Auto, Heat };
PLC_ENUM_NAMES(HeatingMode, "off", "auto", "heat")

class HeatingController : public mplc::ControlUnit {
public:
    using ControlUnit::ControlUnit;

    mplc::Sensor<float> temperature{this, "temperature",
                                    mplc::Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    mplc::Setpoint<float> target{this, "target", 21.0f,
                                 mplc::Options{.unit = "°C", .min = 5, .max = 30, .step = 0.5f, .ha = true}};
    mplc::Setpoint<float> hysteresis{this, "hysteresis", 0.5f,
                                     mplc::Options{.unit = "°C", .min = 0.1f, .max = 5, .step = 0.1f, .mqtt = true}};
    mplc::Setpoint<HeatingMode> mode{this, "mode", HeatingMode::Auto, mplc::Options{.ha = true}};
    mplc::Output<bool> heating{this, "heating", /*safeValue*/ false, mplc::Options{.ha = true}};

    void execute() override {
        switch (mode.get()) {
            case HeatingMode::Off:
                heating = false;
                break;
            case HeatingMode::Heat:
                heating = true;
                break;
            case HeatingMode::Auto:
                if (temperature.quality() != mplc::Quality::Good) {
                    heating = false;  // no trustworthy reading: stay safe
                } else if (temperature < target - hysteresis) {
                    heating = true;
                } else if (temperature > target + hysteresis) {
                    heating = false;
                }  // inside the band: keep the current state
                break;
        }
    }
};
