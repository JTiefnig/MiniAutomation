// PidController: two PID loops, each driving a 0..100 % output (PWM or valve position).
// Shows: fast task class, maxExecTime, a reusable Component instantiated twice.
//
//   plc.every(pid, 50ms);
//
// The board has no driver for analogue outputs yet: bind `output` once one exists.
#pragma once

#include <plc_core.h>

class PidLoop : public mplc::Component {
public:
    using Component::Component;

    mplc::Sensor<float> value{this, "value", mplc::Options{.deadband = 0.05f, .mqtt = true}};
    mplc::Setpoint<float> target{this, "target", 0, mplc::Options{.mqtt = true}};
    mplc::Setpoint<float> kp{this, "kp", 1, mplc::Options{.min = 0, .max = 1000, .mqtt = true}};
    mplc::Setpoint<float> ki{this, "ki", 0, mplc::Options{.min = 0, .max = 1000, .mqtt = true}};  ///< per second
    mplc::Setpoint<float> kd{this, "kd", 0, mplc::Options{.min = 0, .max = 1000, .mqtt = true}};  ///< seconds
    mplc::Output<float> output{this, "output", /*safeValue*/ 0,
                               mplc::Options{.unit = "%", .min = 0, .max = 100, .deadband = 0.5f, .mqtt = true}};

    void update(float dt) {
        if (value.quality() != mplc::Quality::Good) {
            output = 0;
            integral_ = 0;
            primed_ = false;
            return;
        }
        const float v = value, error = target - v;
        const float d = primed_ ? (last_ - v) / dt : 0;  // on the measurement: no kick when target changes
        const float step = ki * error * dt;
        const float sum = kp * error + integral_ + step + kd * d;
        // Anti-windup: stop integrating while the output is at a limit and the error pushes further.
        if (!(sum > 100 && step > 0) && !(sum < 0 && step < 0)) integral_ += step;
        output = kp * error + integral_ + kd * d;  // clamped to min/max by the Output
        last_ = v;
        primed_ = true;
    }

private:
    float integral_ = 0;
    float last_ = 0;
    bool primed_ = false;
};

class PidController : public mplc::ControlUnit {
public:
    PidController(mplc::Node& parent, const char* name) : ControlUnit(parent, name) { setMaxExecTime(20); }

    PidLoop a{this, "a"};
    PidLoop b{this, "b"};

    void execute() override {
        const float dt = static_cast<float>(period()) / 1000;
        a.update(dt);
        b.update(dt);
    }
};
