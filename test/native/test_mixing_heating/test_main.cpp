// MixingHeating under the real runtime, a fake clock and a simulated mixing circuit.
#include <plc_core.h>
#include <unity.h>

#include "../../../examples/mixing_heating/mixing_heating.h"

using namespace mplc;
using namespace std::chrono_literals;

struct FakeClock : Clock {
    Millis t = 0;
    Millis nowMs() const override { return t; }
};
static FakeClock clk;

struct ManualPort : TaskPort {
    bool startTask(const TaskSpec&, void (*)(void*), void*) override { return true; }
    void sleepUntil(Millis) override {}
};

// Boiler at 70 °C, return at 25 °C. The real valve position is unknown to the controller
// and starts half open. Flow follows the mix with a 20 s lag.
struct Fixture {
    ManualPort port;
    Runtime plc{"plc", port};
    MixingHeating c{plc, "circuit"};
    ControlTask* task = nullptr;
    float valve = 50;  // %
    float flow = 40;   // °C
    bool sensorOk = true;
    bool simulate = true;
    Millis openMs = 0, closeMs = 0;
    bool bothSeen = false;

    Fixture() {
        plc.every(c, 200ms);
        TEST_ASSERT_TRUE(plc.start());
        task = plc.task(TaskClass::Normal);
    }
    void cycle() {
        const Millis before = clk.t;
        if (simulate) DriverAccess::write(c.flow, flow, sensorOk ? Quality::Good : Quality::Invalid);
        DriverAccess::write(c.returnTemp, 25.0f);
        clk.t = task->runCycle();
        const float dt = static_cast<float>(clk.t - before) / 1000;
        if (c.valveOpen && c.valveClose) bothSeen = true;
        if (c.valveOpen) openMs += clk.t - before;
        if (c.valveClose) closeMs += clk.t - before;
        const float speed = 100.0f / static_cast<float>(c.valveRuntime.get());
        if (c.valveOpen) valve += speed * dt;
        if (c.valveClose) valve -= speed * dt;
        valve = valve < 0 ? 0 : valve > 100 ? 100 : valve;
        if (c.pump) flow += (25 + valve / 100 * 45 - flow) * dt / 20;
    }
    void run(Millis ms) {
        for (const Millis end = clk.t + ms; static_cast<int32_t>(clk.t - end) < 0;) cycle();
    }
};

void setUp() {
    clk.t = 0;
    setClock(&clk);
}
void tearDown() { setClock(nullptr); }

static void test_boot_in_off_closes_for_one_minute() {
    Fixture f;
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Closing);
    TEST_ASSERT_TRUE(f.c.valveClose);
    TEST_ASSERT_FALSE(f.c.pump);
    f.run(59000);
    TEST_ASSERT_TRUE(f.c.valveClose);
    f.run(1500);
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Off);
    TEST_ASSERT_FALSE(f.c.valveClose);
    TEST_ASSERT_FALSE(f.c.valveOpen);
    TEST_ASSERT_EQUAL_FLOAT(0, f.valve);
    TEST_ASSERT_EQUAL_FLOAT(0, f.c.position);
    f.run(600000);  // stays off and quiet
    TEST_ASSERT_FALSE(f.c.valveClose || f.c.valveOpen || f.c.pump);
    TEST_ASSERT_EQUAL_UINT32(0, f.openMs);
}

static void test_regulates_to_target() {
    Fixture f;
    f.c.target.submit("40");
    f.c.mode.submit("on");
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
    TEST_ASSERT_TRUE(f.c.pump);
    f.run(20 * 60000);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 40, f.flow);
    // Settled: the valve rests most of the time.
    const Millis moved = f.openMs + f.closeMs;
    f.run(10 * 60000);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 40, f.flow);
    TEST_ASSERT_TRUE(f.openMs + f.closeMs - moved < 60000);

    f.c.target.submit("55");
    f.run(20 * 60000);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 55, f.flow);
    TEST_ASSERT_FALSE(f.bothSeen);
}

static void test_off_closes_then_rests() {
    Fixture f;
    f.c.mode.submit("on");
    f.c.target.submit("65");  // far above: the valve keeps opening
    f.flow = 30;
    f.run(5000);
    TEST_ASSERT_TRUE(f.c.valveOpen);
    f.c.mode.submit("off");
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Closing);
    TEST_ASSERT_FALSE(f.c.pump);
    TEST_ASSERT_FALSE(f.c.valveOpen);
    TEST_ASSERT_FALSE(f.c.valveClose);  // pause before reversing
    f.run(1200);
    TEST_ASSERT_TRUE(f.c.valveClose);
    f.run(60000);
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Off);
    TEST_ASSERT_FALSE(f.c.valveClose);
    TEST_ASSERT_EQUAL_FLOAT(0, f.valve);
    TEST_ASSERT_FALSE(f.bothSeen);

    f.c.mode.submit("on");  // straight back to regulating
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
    TEST_ASSERT_TRUE(f.c.pump);
}

static void test_sensor_fault_closes_and_keeps_pump() {
    Fixture f;
    f.c.mode.submit("on");
    f.run(60000);
    f.sensorOk = false;
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::SensorFault);
    TEST_ASSERT_TRUE(f.c.pump);
    f.run(62000);
    TEST_ASSERT_EQUAL_FLOAT(0, f.valve);
    TEST_ASSERT_FALSE(f.c.valveClose);  // not held against the end stop forever
    f.sensorOk = true;
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
}

static void test_no_reading_at_all() {
    Fixture f;
    f.simulate = false;  // flow stays Unconfigured
    f.c.mode.submit("on");
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::SensorFault);
    TEST_ASSERT_TRUE(f.c.valveClose);
    TEST_ASSERT_FALSE(f.c.valveOpen);
}

static void test_overheat() {
    Fixture f;
    f.c.mode.submit("on");
    f.c.limit.submit("50");
    f.run(1000);
    f.flow = 52;
    f.simulate = false;
    DriverAccess::write(f.c.flow, 52.0f);
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Overheat);
    f.run(1200);
    TEST_ASSERT_TRUE(f.c.valveClose);
    TEST_ASSERT_TRUE(f.c.pump);
    DriverAccess::write(f.c.flow, 48.0f);  // within the hysteresis
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Overheat);
    DriverAccess::write(f.c.flow, 46.0f);
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
}

static void test_ranges_and_exposure() {
    Fixture f;
    TEST_ASSERT_TRUE(f.c.target.submit("70") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(f.c.target.submit("10") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(f.c.target.submit("65") == WriteResult::Ok);
    TEST_ASSERT_TRUE(f.c.target.persist());
    TEST_ASSERT_TRUE(f.c.mode.persist());
    TEST_ASSERT_TRUE(f.c.valveRuntime.persist());
    TEST_ASSERT_TRUE(f.c.flow.ha());
    TEST_ASSERT_TRUE(f.c.state.ha());
    TEST_ASSERT_TRUE(f.c.valveRuntime.mqtt());
    TEST_ASSERT_FALSE(f.c.valveRuntime.ha());
    TEST_ASSERT_EQUAL_PTR(&f.c.returnTemp, f.plc.registry().find("plc/circuit/return"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_boot_in_off_closes_for_one_minute);
    RUN_TEST(test_regulates_to_target);
    RUN_TEST(test_off_closes_then_rests);
    RUN_TEST(test_sensor_fault_closes_and_keeps_pump);
    RUN_TEST(test_no_reading_at_all);
    RUN_TEST(test_overheat);
    RUN_TEST(test_ranges_and_exposure);
    return UNITY_END();
}
