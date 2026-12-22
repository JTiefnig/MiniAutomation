// MixingHeating: one water heating circuit with a circulation pump and a three-way
// mixing valve, regulated to a flow temperature.
// Shows: a three-point step controller, a Status state machine, timers over many cycles.
//
//   MixingHeating circuit{plc, "circuit"};
//   plc.every(circuit, 200ms);            // pulse resolution; Normal task
//
// Hardware assumed:
//   flow      temperature of the water going into the circuit, after the valve (required)
//   return    temperature of the water coming back (optional, shown only)
//   pump      one relay
//   valve     an actuator with two relays, open and close, and no position feedback.
//             "open" lets more hot boiler water in, "close" more return water.
//             It may run into its end stop for a while: the actuator switches itself off.
//
// States:
//   off           mode off, valve closed, pump off
//   closing       mode just set to off (or boot in off): valve drives closed for
//                 close_time, pump off; then off
//   regulating    mode on, pump on, valve moved in pulses towards the flow target
//   sensor fault  mode on but the flow reading is not Good: pump on, valve drives closed
//                 for close_time and stays there
//   overheat      mode on and flow above limit: pump on, valve drives closed; back to
//                 regulating once flow is kOverheatHysteresis below limit
//   summer        mode summer: like off (valve closed, pump off), but the pump runs for
//                 pump_kick seconds once a day so it does not seize up
//   pump exercise the daily pump run in summer, valve closed
//
// When summer starts the valve first drives closed (unless it already is). The daily run
// starts at kick_hour if the device knows the time of day (NTP). Without it the first run
// is right after the valve closed, then every 24 h; a restart starts this count again.
//
// Home Assistant shows the circuit as a thermostat (`climate`): modes off and heat, the
// flow target as its temperature and the flow as the current temperature. Summer has no
// thermostat mode: the thermostat shows off, and summer is chosen in the mode select.
//
// Control: every kStepMs the error e = target - flow is checked. Inside the neutral zone
// (target +/- neutral_zone/2) the valve rests. Outside it moves towards the target for
// |e| * gain percent of its stroke, i.e. |e| * gain / 100 * valve_runtime seconds,
// at least kMinPulseMs and at most kStepMs - kReversalMs. The actuator integrates the
// pulses, so this acts like a PI controller on the valve position.
//
// The position is estimated from the time the valve ran (shown as `position`, not used
// for control). After closing it is 0 %. After a boot in mode on it starts at 0 % and
// corrects itself the first time the valve runs into an end stop.
#pragma once

#include <plc_core.h>

enum class CircuitMode { Off, On, Summer };
PLC_ENUM_NAMES(CircuitMode, "off", "on", "summer")
enum class CircuitState { Off, Closing, Regulating, SensorFault, Overheat, Summer, PumpExercise };
PLC_ENUM_NAMES(CircuitState, "off", "closing", "regulating", "sensor fault", "overheat", "summer", "pump exercise")

class MixingHeating : public mplc::ControlUnit {
public:
    static constexpr mplc::Millis kStepMs = 10000;       // one control decision per step
    static constexpr mplc::Millis kMinPulseMs = 1000;    // shorter pulses barely move an actuator
    static constexpr mplc::Millis kReversalMs = 1000;    // pause before the motor changes direction
    static constexpr float kOverheatHysteresis = 3.0f;   // K below limit before regulating again
    static constexpr mplc::Millis kKickIntervalMs = 24UL * 3600 * 1000;  // summer pump run without a clock

    // Inputs
    mplc::Sensor<float> flow{this, "flow", mplc::Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    mplc::Sensor<float> returnTemp{this, "return", mplc::Options{.unit = "°C", .deadband = 0.1f, .ha = true}};

    // Operation
    mplc::Setpoint<CircuitMode> mode{this, "mode", CircuitMode::Off, mplc::Options{.ha = true}};
    mplc::Setpoint<float> target{this, "target", 35.0f,
                                 mplc::Options{.unit = "°C", .min = 15, .max = 65, .step = 0.5f, .ha = true}};

    // Configuration, on MQTT but not in Home Assistant
    mplc::Setpoint<float> limit{this, "limit", 70.0f,
                                mplc::Options{.unit = "°C", .min = 30, .max = 90, .step = 1, .mqtt = true}};
    mplc::Setpoint<int> valveRuntime{this, "valve_runtime", 60,
                                     mplc::Options{.unit = "s", .min = 10, .max = 600, .mqtt = true}};
    mplc::Setpoint<int> closeTime{this, "close_time", 60,
                                  mplc::Options{.unit = "s", .min = 10, .max = 900, .mqtt = true}};
    mplc::Setpoint<float> neutralZone{this, "neutral_zone", 1.0f,
                                      mplc::Options{.unit = "K", .min = 0.2f, .max = 5, .step = 0.1f, .mqtt = true}};
    mplc::Setpoint<float> gain{this, "gain", 2.0f,
                               mplc::Options{.unit = "%/K", .min = 0.1f, .max = 20, .step = 0.1f, .mqtt = true}};
    mplc::Setpoint<int> pumpKick{this, "pump_kick", 60, mplc::Options{.unit = "s", .min = 10, .max = 600, .mqtt = true}};
    mplc::Setpoint<int> kickHour{this, "kick_hour", 10, mplc::Options{.unit = "h", .min = 0, .max = 23, .mqtt = true}};

    // Outputs
    mplc::Output<bool> pump{this, "pump", /*safeValue*/ false, mplc::Options{.ha = true}};
    mplc::Output<bool> valveOpen{this, "valve_open", /*safeValue*/ false, mplc::Options{.ha = true}};
    mplc::Output<bool> valveClose{this, "valve_close", /*safeValue*/ false, mplc::Options{.ha = true}};

    // Feedback
    mplc::Status<CircuitState> state{this, "state", CircuitState::Off, mplc::Options{.ha = true}};
    mplc::Variable<float> position{this, "position", 0,
                                   mplc::Options{.unit = "%", .min = 0, .max = 100, .deadband = 1, .ha = true}};

    // Home Assistant thermostat over mode, target and flow.
    static constexpr mplc::HaMap kHaModes[] = {{"off", "off"}, {"on", "heat"}};
    static constexpr mplc::HaMap kHaActions[] = {{"off", "off"},           {"closing", "off"},
                                                 {"regulating", "heating"}, {"sensor fault", "idle"},
                                                 {"overheat", "idle"},      {"summer", "off"},
                                                 {"pump exercise", "fan"}};
    mplc::HaClimate climate{this, "climate", mode, kHaModes, target, flow};

    MixingHeating(mplc::Node& parent, const char* name) : ControlUnit(parent, name) {
        climate.setAction(state, kHaActions);
    }

    void execute() override {
        const mplc::Millis t = mplc::now();
        const bool boot = !started_;  // position unknown: close first when off
        trackPosition(t);

        if (mode != CircuitMode::On) {
            const bool closed = state == CircuitState::Off || state == CircuitState::Summer ||
                                state == CircuitState::PumpExercise;
            if (boot || (!closed && state != CircuitState::Closing)) startClosing(t, CircuitState::Closing);
            if (state == CircuitState::Closing && !closing(t)) state = CircuitState::Off;
            if (mode == CircuitMode::Summer) summer(t);
            else if (state == CircuitState::Summer || state == CircuitState::PumpExercise) state = CircuitState::Off;
            pump = state == CircuitState::PumpExercise;
            drive(closing(t) ? -1 : 0, t);
            return;
        }

        pump = true;
        if (flow.quality() != mplc::Quality::Good) {
            if (state != CircuitState::SensorFault) startClosing(t, CircuitState::SensorFault);
        } else if (flow > limit) {
            if (state != CircuitState::Overheat) startClosing(t, CircuitState::Overheat);
        } else if (state != CircuitState::Regulating &&
                   !(state == CircuitState::Overheat && flow > limit - kOverheatHysteresis)) {
            state = CircuitState::Regulating;
            stepStart_ = t - kStepMs;  // decide at once
            pulseDir_ = 0;
        }

        if (state == CircuitState::Regulating) drive(regulate(t), t);
        else drive(closing(t) ? -1 : 0, t);
    }

private:
    static bool reached(mplc::Millis t, mplc::Millis until) { return static_cast<int32_t>(t - until) >= 0; }

    void startClosing(mplc::Millis t, CircuitState s) {
        state = s;
        closeUntil_ = t + static_cast<mplc::Millis>(closeTime) * 1000;
    }
    bool closing(mplc::Millis t) const { return !reached(t, closeUntil_); }

    // Valve closed, pump off, except for the daily pump run.
    void summer(mplc::Millis t) {
        if (state == CircuitState::Off) {  // valve closed: from now on summer
            state = CircuitState::Summer;
            nextKick_ = t;  // without a clock: run at once
        }
        if (state == CircuitState::PumpExercise && reached(t, kickUntil_)) state = CircuitState::Summer;
        if (state != CircuitState::Summer) return;

        const mplc::TimeOfDay tod = mplc::timeOfDay();
        const bool due = tod.valid ? tod.hour == kickHour && tod.weekday != lastKickDay_ : reached(t, nextKick_);
        if (!due) return;
        state = CircuitState::PumpExercise;
        kickUntil_ = t + static_cast<mplc::Millis>(pumpKick) * 1000;
        nextKick_ = t + kKickIntervalMs;
        if (tod.valid) lastKickDay_ = tod.weekday;
    }

    // Direction for this cycle: +1 open, -1 close, 0 rest.
    int regulate(mplc::Millis t) {
        if (reached(t, stepStart_ + kStepMs)) {
            stepStart_ = t;
            const float e = target - flow;
            const float half = neutralZone / 2;
            if (e > -half && e < half) {
                pulseDir_ = 0;
            } else {
                const float ms = (e < 0 ? -e : e) * gain / 100 * static_cast<float>(valveRuntime) * 1000;
                mplc::Millis pulse = static_cast<mplc::Millis>(ms);
                if (pulse < kMinPulseMs) pulse = kMinPulseMs;
                if (pulse > kStepMs - kReversalMs) pulse = kStepMs - kReversalMs;
                pulseDir_ = e > 0 ? 1 : -1;
                pulseEnd_ = t + pulse;
            }
        }
        if (pulseDir_ != 0 && reached(t, pulseEnd_)) pulseDir_ = 0;
        return pulseDir_;
    }

    // Never both relays, and a pause before the motor changes direction.
    void drive(int dir, mplc::Millis t) {
        const int running = valveOpen ? 1 : valveClose ? -1 : 0;
        if (running != 0 && dir != running) {
            stoppedAt_ = t;
            lastDir_ = running;
        }
        if (dir != 0 && dir == -lastDir_ && !reached(t, stoppedAt_ + kReversalMs)) dir = 0;
        valveOpen = dir > 0;
        valveClose = dir < 0;
    }

    // Integrates the time the valve ran during the last cycle.
    void trackPosition(mplc::Millis t) {
        const mplc::Millis dt = started_ ? t - lastT_ : 0;
        lastT_ = t;
        started_ = true;
        const int dir = valveOpen ? 1 : valveClose ? -1 : 0;
        if (dir == 0 || dt == 0) return;
        float p = position + dir * static_cast<float>(dt) / (static_cast<float>(valveRuntime) * 10);
        position = p < 0 ? 0 : p > 100 ? 100 : p;
    }

    mplc::Millis closeUntil_ = 0;
    mplc::Millis stepStart_ = 0;
    mplc::Millis pulseEnd_ = 0;
    mplc::Millis stoppedAt_ = 0;
    mplc::Millis lastT_ = 0;
    mplc::Millis nextKick_ = 0;
    mplc::Millis kickUntil_ = 0;
    int lastKickDay_ = -1;
    int pulseDir_ = 0;
    int lastDir_ = 0;
    bool started_ = false;
};
