// PumpController: circulation pump that follows a heating demand, runs on for a while
// afterwards, and turns for 30 s after a week of standstill so that it does not seize.
// Shows: an internal Variable shared between two units, timers that span many cycles.
//
//   mplc::Variable<bool> demand{&plc, "demand"};       // written by a heating unit
//   PumpController pump{plc, "pump", demand};
//   plc.every(pump, 1s);
#pragma once

#include <plc_core.h>

class PumpController : public mplc::ControlUnit {
public:
    static constexpr mplc::Millis kWeek = 7u * 24 * 3600 * 1000;
    static constexpr mplc::Millis kExercise = 30 * 1000;

    PumpController(mplc::Node& parent, const char* name, const mplc::Variable<bool>& demand)
        : ControlUnit(parent, name), demand_(demand) {}

    mplc::Setpoint<int> runOn{this, "run_on", 180, mplc::Options{.unit = "s", .min = 0, .max = 1800, .ha = true}};
    mplc::Output<bool> pump{this, "pump", /*safeValue*/ false, mplc::Options{.ha = true}};

    void setup() override { lastRun_ = mplc::now(); }

    void execute() override {
        const mplc::Millis t = mplc::now();
        if (demand_) {
            runUntil_ = t + static_cast<mplc::Millis>(runOn) * 1000;
            running_ = true;
        } else if (!running_ && t - lastRun_ >= kWeek) {
            runUntil_ = t + kExercise;
            running_ = true;
        } else if (running_ && static_cast<int32_t>(t - runUntil_) >= 0) {  // safe when the clock wraps
            running_ = false;
        }
        if (running_) lastRun_ = t;
        pump = running_;
    }

private:
    const mplc::Variable<bool>& demand_;
    mplc::Millis runUntil_ = 0;
    mplc::Millis lastRun_ = 0;
    bool running_ = false;
};
