// FrostGuard: sits between a heating request and the relay. Below the limit it heats
// whatever the request says; with a broken sensor it goes to the safe state.
// Shows: quality handling, safe-state rules, Status<E>.
//
//   mplc::Variable<bool> request{&plc, "request"};     // written by the normal controller
//   FrostGuard guard{plc, "frost_guard", request};
//   plc.every(guard, 1s);
#pragma once

#include <plc_core.h>

enum class FrostState { Normal, Frost, SensorFault };
PLC_ENUM_NAMES(FrostState, "normal", "frost", "sensor fault")

class FrostGuard : public mplc::ControlUnit {
public:
    FrostGuard(mplc::Node& parent, const char* name, const mplc::Variable<bool>& request)
        : ControlUnit(parent, name), request_(request) {}

    mplc::Sensor<float> temperature{this, "temperature", mplc::Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    mplc::Setpoint<float> limit{this, "limit", 5,
                                mplc::Options{.unit = "°C", .min = 2, .max = 10, .step = 0.5f, .ha = true}};
    mplc::Output<bool> heating{this, "heating", /*safeValue*/ false, mplc::Options{.ha = true}};
    mplc::Status<FrostState> state{this, "state", FrostState::Normal, mplc::Options{.ha = true}};

    void execute() override {
        if (temperature.quality() != mplc::Quality::Good) {
            heating.forceSafe();
            state = FrostState::SensorFault;
            return;
        }
        if (temperature < limit) state = FrostState::Frost;
        else if (temperature > limit + 1.0f || state == FrostState::SensorFault) state = FrostState::Normal;
        heating = state == FrostState::Frost || request_;
    }

private:
    const mplc::Variable<bool>& request_;
};
