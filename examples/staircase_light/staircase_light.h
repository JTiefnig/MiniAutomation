// StaircaseLight: a button turns the light on for a while; pressing again restarts the time.
// Shows: event-driven unit with watch() and a one-shot timer, no periodic code.
//
//   plc.onEvents(light, mplc::TaskClass::Fast);
#pragma once

#include <plc_core.h>

class StaircaseLight : public mplc::ControlUnit {
public:
    StaircaseLight(mplc::Node& parent, const char* name) : ControlUnit(parent, name) { watch(button); }

    mplc::Sensor<bool> button{this, "button", mplc::Options{.mqtt = true}};
    mplc::Setpoint<int> onTime{this, "on_time", 120, mplc::Options{.unit = "s", .min = 5, .max = 3600, .ha = true}};
    mplc::Output<bool> light{this, "light", /*safeValue*/ false, mplc::Options{.ha = true}};

    void onEvent(const mplc::Events& e) override {
        const bool usable = button.quality() == mplc::Quality::Good;
        if (e.changed && usable && button) {
            light = true;
            startTimer(static_cast<mplc::Millis>(onTime) * 1000);
        } else if (e.timer) {
            light = false;
        }
    }
};
