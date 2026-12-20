// ValveTimer: opens a valve at up to two times of day, e.g. for watering.
// Shows: slow task class, Status<E>, time of day, a Component used twice.
//
//   plc.every(timer, 1s);
//
// Needs a time server (net/ntp_server). Without a valid time the valve stays closed.
#pragma once

#include <plc_core.h>

enum class ValveOverride { Auto, Open, Closed };
PLC_ENUM_NAMES(ValveOverride, "auto", "open", "closed")
enum class ValveState { Closed, Scheduled, Manual, NoTime };
PLC_ENUM_NAMES(ValveState, "closed", "scheduled", "manual", "no time")

struct ValveSlot : mplc::Component {
    using Component::Component;
    mplc::Setpoint<bool> enabled{this, "enabled", false, mplc::Options{.ha = true}};
    mplc::Setpoint<int> hour{this, "hour", 6, mplc::Options{.min = 0, .max = 23, .ha = true}};
    mplc::Setpoint<int> minute{this, "minute", 0, mplc::Options{.min = 0, .max = 59, .ha = true}};
    mplc::Setpoint<int> duration{this, "duration", 10, mplc::Options{.unit = "min", .min = 1, .max = 240, .ha = true}};

    bool active(int minuteOfDay) const {
        const int since = (minuteOfDay - (hour * 60 + minute) + 1440) % 1440;  // also across midnight
        return enabled && since < duration;
    }
};

class ValveTimer : public mplc::ControlUnit {
public:
    using ControlUnit::ControlUnit;

    ValveSlot morning{this, "morning"};
    ValveSlot evening{this, "evening"};
    mplc::Setpoint<ValveOverride> manual{this, "override", ValveOverride::Auto,
                                         mplc::Options{.ha = true, .persist = false}};
    mplc::Output<bool> valve{this, "valve", /*safeValue*/ false, mplc::Options{.ha = true}};
    mplc::Status<ValveState> state{this, "state", ValveState::Closed, mplc::Options{.ha = true}};

    void execute() override {
        const mplc::TimeOfDay t = mplc::timeOfDay();
        if (manual != ValveOverride::Auto) {
            valve = manual == ValveOverride::Open;
            state = ValveState::Manual;
        } else if (!t.valid) {
            valve = false;
            state = ValveState::NoTime;
        } else {
            valve = morning.active(t.minuteOfDay()) || evening.active(t.minuteOfDay());
            state = valve ? ValveState::Scheduled : ValveState::Closed;
        }
    }
};
