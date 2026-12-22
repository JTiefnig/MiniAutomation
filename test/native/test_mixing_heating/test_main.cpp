// MixingHeating under the real runtime, a fake clock and a simulated mixing circuit.
#include <plc_core.h>
#include <unity.h>

#include <cstring>
#include <string>
#include <vector>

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

static TimeOfDay wall;  // invalid unless a test sets it

void setUp() {
    clk.t = 0;
    setClock(&clk);
    wall = TimeOfDay{};
    setTimeOfDaySource([] { return wall; });
}
void tearDown() {
    setClock(nullptr);
    setTimeOfDaySource(nullptr);
}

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

// Runs until the pump changes, at most ms. Returns how long that took.
static Millis untilPump(Fixture& f, bool on, Millis ms) {
    const Millis start = clk.t;
    while (static_cast<bool>(f.c.pump) != on && clk.t - start < ms) f.cycle();
    return clk.t - start;
}

static void test_summer_boot_closes_then_runs_pump_daily() {
    Fixture f;
    f.c.mode.submit("summer");
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Closing);
    TEST_ASSERT_TRUE(f.c.valveClose);
    TEST_ASSERT_FALSE(f.c.pump);
    // The pump starts only once the valve is closed.
    TEST_ASSERT_UINT32_WITHIN(400, 60000, untilPump(f, true, 70000));
    TEST_ASSERT_TRUE(f.c.state == CircuitState::PumpExercise);
    TEST_ASSERT_EQUAL_FLOAT(0, f.valve);
    TEST_ASSERT_FALSE(f.c.valveClose || f.c.valveOpen);
    TEST_ASSERT_UINT32_WITHIN(400, 60000, untilPump(f, false, 70000));
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Summer);
    // Next run a day after the first one started.
    TEST_ASSERT_UINT32_WITHIN(400, 24 * 3600000UL - 60000, untilPump(f, true, 25 * 3600000UL));
    TEST_ASSERT_UINT32_WITHIN(400, 60000, untilPump(f, false, 70000));
    TEST_ASSERT_EQUAL_UINT32(0, f.openMs);
    TEST_ASSERT_FALSE(f.bothSeen);
}

static void test_summer_run_length_is_set_by_pump_kick() {
    Fixture f;
    f.c.pumpKick.submit("120");
    f.c.mode.submit("summer");
    untilPump(f, true, 70000);
    TEST_ASSERT_UINT32_WITHIN(400, 120000, untilPump(f, false, 130000));
}

static void test_summer_with_clock_runs_at_kick_hour() {
    wall = TimeOfDay{true, /*weekday*/ 1, /*hour*/ 8, 0};
    Fixture f;
    f.c.mode.submit("summer");
    f.run(10 * 60000);  // closed, but not yet 10 o'clock
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Summer);
    TEST_ASSERT_FALSE(f.c.pump);
    wall.hour = 10;
    f.cycle();
    TEST_ASSERT_TRUE(f.c.pump);
    TEST_ASSERT_UINT32_WITHIN(400, 60000, untilPump(f, false, 70000));
    f.run(30 * 60000);  // still 10 o'clock: once a day only
    TEST_ASSERT_FALSE(f.c.pump);
    wall.weekday = 2;
    f.cycle();
    TEST_ASSERT_TRUE(f.c.pump);
}

static void test_summer_mode_changes() {
    Fixture f;
    f.c.mode.submit("on");
    f.run(60000);
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
    f.c.mode.submit("summer");  // from heating: close first, pump off meanwhile
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Closing);
    TEST_ASSERT_FALSE(f.c.pump);
    untilPump(f, true, 70000);
    TEST_ASSERT_TRUE(f.c.state == CircuitState::PumpExercise);
    f.c.mode.submit("off");  // stops the run at once, no second closing
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Off);
    TEST_ASSERT_FALSE(f.c.pump || f.c.valveClose);
    f.c.mode.submit("summer");  // already closed: straight to summer
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::PumpExercise);
    f.c.mode.submit("on");
    f.cycle();
    TEST_ASSERT_TRUE(f.c.state == CircuitState::Regulating);
    TEST_ASSERT_TRUE(f.c.pump);
}

static void test_ranges_and_exposure() {
    Fixture f;
    TEST_ASSERT_TRUE(f.c.target.submit("70") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(f.c.target.submit("10") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(f.c.target.submit("65") == WriteResult::Ok);
    TEST_ASSERT_TRUE(f.c.target.persist());
    TEST_ASSERT_TRUE(f.c.mode.persist());
    TEST_ASSERT_TRUE(f.c.valveRuntime.persist());
    TEST_ASSERT_TRUE(f.c.pumpKick.persist());
    TEST_ASSERT_TRUE(f.c.kickHour.submit("24") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(f.c.flow.ha());
    TEST_ASSERT_TRUE(f.c.state.ha());
    TEST_ASSERT_TRUE(f.c.valveRuntime.mqtt());
    TEST_ASSERT_FALSE(f.c.valveRuntime.ha());
    TEST_ASSERT_EQUAL_PTR(&f.c.returnTemp, f.plc.registry().find("plc/circuit/return"));
}

struct FakeBroker : MqttTransport {
    struct Msg {
        std::string topic, payload;
        bool retain;
    };
    std::vector<Msg> msgs;
    bool publish(const char* t, const char* p, uint8_t, bool r) override {
        msgs.push_back({t, p, r});
        return true;
    }
    bool subscribe(const char*, uint8_t) override { return true; }
    const Msg* last(const std::string& topic) const {
        for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
            if (it->topic == topic) return &*it;
        }
        return nullptr;
    }
};

static void test_home_assistant_thermostat() {
    Fixture f;
    FakeBroker broker;
    MqttBridgeConfig cfg;
    cfg.deviceId = "dev1";
    cfg.deviceName = "Boiler room";
    cfg.swVersion = "1.0";
    MqttBridge bridge{f.plc, broker, cfg};
    TEST_ASSERT_TRUE(bridge.begin());
    bridge.onConnected();
    for (int i = 0; i < 5; ++i) {
        bridge.poll();
        clk.t += 2000;
    }
    const auto* climate = broker.last("homeassistant/climate/dev1/circuit_climate/config");
    TEST_ASSERT_NOT_NULL(climate);
    TEST_ASSERT_TRUE(climate->retain);
    TEST_ASSERT_EQUAL_STRING(
        "{\"name\":\"circuit\",\"unique_id\":\"dev1_circuit_climate\","
        "\"mode_state_topic\":\"plc/circuit/mode\","
        "\"mode_state_template\":\"{% set m = {'off':'off','on':'heat'} %}{{ m.get(value, 'off') }}\","
        "\"mode_command_topic\":\"plc/circuit/mode/set\","
        "\"mode_command_template\":\"{% set m = {'off':'off','heat':'on'} %}{{ m.get(value, 'off') }}\","
        "\"modes\":[\"off\",\"heat\"],"
        "\"temperature_state_topic\":\"plc/circuit/target\",\"temperature_command_topic\":\"plc/circuit/target/set\","
        "\"current_temperature_topic\":\"plc/circuit/flow\",\"action_topic\":\"plc/circuit/state\","
        "\"action_template\":\"{% set m = {'off':'off','closing':'off','regulating':'heating',"
        "'sensor fault':'idle','overheat':'idle','summer':'off','pump exercise':'fan'} %}{{ m.get(value, 'idle') }}\","
        "\"min_temp\":15,\"max_temp\":65,\"temp_step\":0.5,\"temperature_unit\":\"C\",\"precision\":0.1,"
        "\"availability\":[{\"topic\":\"plc/status\"}],\"device\":{\"identifiers\":[\"dev1\"],"
        "\"name\":\"Boiler room\",\"manufacturer\":\"MiniAutomation\",\"sw_version\":\"1.0\"}}",
        climate->payload.c_str());
    // The parts stay entities of their own.
    TEST_ASSERT_NOT_NULL(broker.last("homeassistant/select/dev1/circuit_mode/config"));
    TEST_ASSERT_NOT_NULL(broker.last("homeassistant/number/dev1/circuit_target/config"));

    // Home Assistant's "heat" arrives as our "on".
    const char* topic = "plc/circuit/mode/set";
    bridge.onMessage(topic, std::strlen(topic), "on", 2, false);
    f.cycle();
    TEST_ASSERT_TRUE(f.c.mode == CircuitMode::On);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_boot_in_off_closes_for_one_minute);
    RUN_TEST(test_regulates_to_target);
    RUN_TEST(test_off_closes_then_rests);
    RUN_TEST(test_sensor_fault_closes_and_keeps_pump);
    RUN_TEST(test_no_reading_at_all);
    RUN_TEST(test_overheat);
    RUN_TEST(test_summer_boot_closes_then_runs_pump_daily);
    RUN_TEST(test_summer_run_length_is_set_by_pump_kick);
    RUN_TEST(test_summer_with_clock_runs_at_kick_hour);
    RUN_TEST(test_summer_mode_changes);
    RUN_TEST(test_ranges_and_exposure);
    RUN_TEST(test_home_assistant_thermostat);
    return UNITY_END();
}
