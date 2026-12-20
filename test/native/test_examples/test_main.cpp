// The example control units (heating has its own test), driven by a fake clock.
#include <plc_core.h>
#include <unity.h>

#include "../../../examples/frost_guard/frost_guard.h"
#include "../../../examples/pid/pid_controller.h"
#include "../../../examples/pump/pump_controller.h"
#include "../../../examples/staircase_light/staircase_light.h"
#include "../../../examples/valve_timer/valve_timer.h"

using namespace mplc;
using namespace std::chrono_literals;

struct FakeClock : Clock {
    Millis t = 0;
    Millis nowMs() const override { return t; }
};
static FakeClock clk;
static TimeOfDay wall;

struct ManualPort : TaskPort {
    bool startTask(const TaskSpec&, void (*)(void*), void*) override { return true; }
    void sleepUntil(Millis) override {}
};

struct Plc {
    ManualPort port;
    Runtime plc{"plc", port};
    void start() { TEST_ASSERT_TRUE(plc.start()); }
    void run(TaskClass c, Millis ms) {
        for (const Millis end = clk.t + ms; static_cast<int32_t>(clk.t - end) < 0;) clk.t = plc.task(c)->runCycle();
    }
    void cycle(TaskClass c) { clk.t = plc.task(c)->runCycle(); }
};

static void at(int hour, int minute) {
    wall.valid = true;
    wall.hour = hour;
    wall.minute = minute;
}

static void test_valve_schedule() {
    Plc p;
    ValveTimer v{p.plc, "valve"};
    p.plc.every(v, 1s);
    p.start();
    v.morning.enabled = true;
    v.evening.enabled = true;
    v.evening.hour = 23;
    v.evening.minute = 55;
    const auto open = [&] {
        p.cycle(TaskClass::Slow);
        return v.valve.get();
    };
    TEST_ASSERT_FALSE(open());  // no time yet
    TEST_ASSERT_TRUE(v.state == ValveState::NoTime);
    at(5, 59);
    TEST_ASSERT_FALSE(open());
    at(6, 0);
    TEST_ASSERT_TRUE(open());
    TEST_ASSERT_TRUE(v.state == ValveState::Scheduled);
    at(6, 9);
    TEST_ASSERT_TRUE(open());
    at(6, 10);
    TEST_ASSERT_FALSE(open());
    at(0, 4);  // started at 23:55
    TEST_ASSERT_TRUE(open());
    at(0, 5);
    TEST_ASSERT_FALSE(open());
    v.manual.submit("open");
    TEST_ASSERT_TRUE(open());
    TEST_ASSERT_TRUE(v.state == ValveState::Manual);
    at(6, 5);
    v.manual.submit("closed");
    TEST_ASSERT_FALSE(open());
}

static void test_staircase_light() {
    Plc p;
    StaircaseLight l{p.plc, "light"};
    p.plc.onEvents(l, TaskClass::Fast);
    p.start();
    l.onTime.submit("10");
    const auto press = [&] {
        DriverAccess::write(l.button, true);
        p.cycle(TaskClass::Fast);
        DriverAccess::write(l.button, false);
        p.cycle(TaskClass::Fast);
    };
    p.run(TaskClass::Fast, 100);
    TEST_ASSERT_FALSE(l.light);
    press();
    TEST_ASSERT_TRUE(l.light);
    p.run(TaskClass::Fast, 8000);
    press();  // restarts the time
    p.run(TaskClass::Fast, 8000);
    TEST_ASSERT_TRUE(l.light);
    p.run(TaskClass::Fast, 2100);
    TEST_ASSERT_FALSE(l.light);
    const uint32_t runs = l.stats().runs();
    p.run(TaskClass::Fast, 5000);
    TEST_ASSERT_EQUAL_UINT32(runs, l.stats().runs());  // idle means idle
}

static void test_pump_run_on_and_exercise() {
    clk.t = 0xFFFFFFFFu - 60000;  // the millisecond clock wraps during the run-on time
    Plc p;
    Variable<bool> demand{&p.plc, "demand"};
    PumpController c{p.plc, "pump", demand};
    p.plc.every(c, 1s);
    p.start();
    p.run(TaskClass::Slow, 5000);
    TEST_ASSERT_FALSE(c.pump);
    demand = true;
    p.run(TaskClass::Slow, 5000);
    TEST_ASSERT_TRUE(c.pump);
    demand = false;
    p.run(TaskClass::Slow, 175000);
    TEST_ASSERT_TRUE(c.pump);
    p.run(TaskClass::Slow, 10000);
    TEST_ASSERT_FALSE(c.pump);

    clk.t += PumpController::kWeek - 60000;
    p.cycle(TaskClass::Slow);
    TEST_ASSERT_FALSE(c.pump);
    p.run(TaskClass::Slow, 61000);
    TEST_ASSERT_TRUE(c.pump);
    p.run(TaskClass::Slow, 31000);
    TEST_ASSERT_FALSE(c.pump);
}

static void test_pid_reaches_both_targets_without_windup() {
    Plc p;
    PidController c{p.plc, "pid"};
    p.plc.every(c, 50ms);
    p.start();
    PidLoop* loops[] = {&c.a, &c.b};
    float temp[] = {20, 20};
    for (PidLoop* l : loops) {
        l->kp.submit("4");
        l->ki.submit("0.5");
        l->kd.submit("0.5");
    }
    c.a.target.submit("50");
    c.b.target.submit("35");
    float peak = 0;
    for (int i = 0; i < 20 * 120; ++i) {  // first-order plant: 100 % heats by 60 K, 5 s lag
        for (int k = 0; k < 2; ++k) {
            temp[k] += (20 + 0.6f * loops[k]->output - temp[k]) * 0.05f / 5;
            DriverAccess::write(loops[k]->value, temp[k]);
        }
        p.cycle(TaskClass::Fast);
        TEST_ASSERT_TRUE(c.a.output >= 0 && c.a.output <= 100);
        if (temp[0] > peak) peak = temp[0];
    }
    TEST_ASSERT_FLOAT_WITHIN(0.2f, 50, temp[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.2f, 35, temp[1]);
    TEST_ASSERT_TRUE(peak < 56);

    // An unreachable target must not delay the way back.
    c.a.target.submit("200");
    for (int i = 0; i < 20 * 120; ++i) p.cycle(TaskClass::Fast);
    TEST_ASSERT_EQUAL_FLOAT(100, c.a.output);
    c.a.target.submit("0");
    for (int i = 0; i < 3; ++i) p.cycle(TaskClass::Fast);
    TEST_ASSERT_EQUAL_FLOAT(0, c.a.output);

    DriverAccess::setQuality(c.b.value, Quality::Invalid);
    p.cycle(TaskClass::Fast);
    p.cycle(TaskClass::Fast);
    TEST_ASSERT_EQUAL_FLOAT(0, c.b.output);
}

static void test_frost_guard() {
    Plc p;
    Variable<bool> request{&p.plc, "request"};
    FrostGuard g{p.plc, "guard", request};
    p.plc.every(g, 1s);
    p.start();
    const auto heats = [&](float t, Quality q = Quality::Good) {
        DriverAccess::write(g.temperature, t, q);
        p.cycle(TaskClass::Slow);
        return g.heating.get();
    };
    TEST_ASSERT_FALSE(heats(10));
    request = true;
    TEST_ASSERT_TRUE(heats(10));
    request = false;
    TEST_ASSERT_FALSE(heats(5.5f));
    TEST_ASSERT_TRUE(heats(4.9f));
    TEST_ASSERT_TRUE(heats(5.5f));  // hysteresis
    TEST_ASSERT_FALSE(heats(6.1f));
    request = true;
    TEST_ASSERT_FALSE(heats(-127, Quality::Invalid));  // a broken sensor is not frost
    TEST_ASSERT_TRUE(g.state == FrostState::SensorFault);
    request = false;
    TEST_ASSERT_FALSE(heats(5.5f));
    TEST_ASSERT_TRUE(g.state == FrostState::Normal);
}

void setUp() {
    clk.t = 0;
    wall = {};
    setClock(&clk);
    setTimeOfDaySource([] { return wall; });
}
void tearDown() {
    setClock(nullptr);
    setTimeOfDaySource(nullptr);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_valve_schedule);
    RUN_TEST(test_staircase_light);
    RUN_TEST(test_pump_run_on_and_exercise);
    RUN_TEST(test_pid_reaches_both_targets_without_windup);
    RUN_TEST(test_frost_guard);
    return UNITY_END();
}
