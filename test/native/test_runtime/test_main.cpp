// Scheduler and scan-cycle behaviour, driven by a fake clock without threads.
#include <plc_core.h>
#include <core/host_port.h>
#include <unity.h>

#include <atomic>
#include <thread>

using namespace mplc;
using namespace std::chrono_literals;

struct FakeClock : Clock {
    std::atomic<Millis> t{10000};
    Millis nowMs() const override { return t.load(); }
    void advance(Millis d) { t += d; }
};
static FakeClock clk;

/// Records started tasks without running them; the test drives cycles itself.
struct ManualPort : TaskPort {
    int started = 0;
    bool startTask(const TaskSpec&, void (*)(void*), void*) override {
        ++started;
        return true;
    }
    void sleepUntil(Millis) override {}
};

void setUp() {
    clk.t = 10000;
    setClock(&clk);
}
void tearDown() { setClock(nullptr); }

/// Runs cycles of task until the clock reaches `until`, jumping to each wake time.
static void runUntil(ControlTask& task, Millis until) {
    while (static_cast<int32_t>(until - clk.t.load()) > 0) {
        const Millis next = task.runCycle();
        clk.t = next;
    }
}

struct Counter : ControlUnit {
    using ControlUnit::ControlUnit;
    int runs = 0;
    int setups = 0;
    Events lastEvents;
    int events = 0;
    Millis busy = 0;  // fake execution time
    void setup() override { ++setups; }
    void execute() override {
        ++runs;
        clk.advance(busy);
    }
    void onEvent(const Events& e) override {
        ++events;
        lastEvents = e;
    }
};

// ---- the plan's Heating unit --------------------------------------------------

class Heating : public ControlUnit {
public:
    using ControlUnit::ControlUnit;
    Sensor<float> temperature{this, "temperature", Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    Setpoint<float> target{this, "target", 21.0f, Options{.min = 5, .max = 30, .ha = true}};
    Output<bool> heating{this, "heating", /*safeValue*/ false, Options{.ha = true}};
    Variable<float> demand{this, "demand", 0.0f};
    void execute() override {
        demand = target - temperature;
        heating = demand > 0.5f || (heating && demand > -0.5f);
    }
};

static void test_heating_demonstrator_at_500ms() {
    ManualPort port;
    Runtime plc{"plc", port};
    Heating ctrl{plc, "controller1"};
    plc.every(ctrl, 500ms);
    TEST_ASSERT_TRUE(plc.start());
    TEST_ASSERT_EQUAL_INT(2, port.started);  // Normal task + housekeeping

    ControlTask& task = *plc.task(TaskClass::Normal);
    TEST_ASSERT_EQUAL_UINT32(500, task.basePeriod());
    TEST_ASSERT_EQUAL_PTR(&ctrl.heating, plc.registry().find("plc/controller1/heating"));

    DriverAccess::write(ctrl.temperature, 19.0f);  // driver: parked until copy-in
    TEST_ASSERT_TRUE(ctrl.temperature.quality() == Quality::Unconfigured);
    runUntil(task, clk.t + 1);
    TEST_ASSERT_TRUE(ctrl.heating);  // committed after the cycle
    TEST_ASSERT_EQUAL_FLOAT(2.0f, ctrl.demand.get());

    ctrl.target.submit("18");  // MQTT
    runUntil(task, clk.t + 500);
    TEST_ASSERT_FALSE(ctrl.heating);

    ctrl.heating = true;  // not the owning task: refused
    TEST_ASSERT_FALSE(ctrl.heating);
    TEST_ASSERT_EQUAL_UINT32(1, ctrl.heating.ownerViolations());
}

static void test_base_period_is_gcd_and_units_run_on_their_period() {
    ManualPort port;
    Runtime plc{"plc", port};
    Counter a{plc, "a"}, b{plc, "b"};
    plc.every(a, 200, TaskClass::Normal);
    plc.every(b, 500, TaskClass::Normal);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);
    TEST_ASSERT_EQUAL_UINT32(100, task.basePeriod());
    TEST_ASSERT_NULL(plc.task(TaskClass::Fast));

    runUntil(task, clk.t + 2000);
    TEST_ASSERT_EQUAL_INT(1, a.setups);
    TEST_ASSERT_EQUAL_INT(10, a.runs);
    TEST_ASSERT_EQUAL_INT(4, b.runs);
    TEST_ASSERT_EQUAL_UINT32(20, task.stats().runs());
    TEST_ASSERT_EQUAL_UINT32(0, task.overruns());
}

static void test_task_class_follows_period() {
    ManualPort port;
    Runtime plc{"plc", port};
    Counter f{plc, "f"}, n{plc, "n"}, s{plc, "s"};
    plc.every(f, 20ms);
    plc.every(n, 500ms);
    plc.every(s, 5000ms);
    TEST_ASSERT_TRUE(plc.start());
    TEST_ASSERT_TRUE(f.taskClass() == TaskClass::Fast);
    TEST_ASSERT_TRUE(n.taskClass() == TaskClass::Normal);
    TEST_ASSERT_TRUE(s.taskClass() == TaskClass::Slow);
    TEST_ASSERT_EQUAL_INT(4, port.started);
}

static void test_overrun_skips_instead_of_catching_up() {
    ManualPort port;
    Runtime plc{"plc", port};
    Counter slow{plc, "slow"};
    plc.every(slow, 100, TaskClass::Normal);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);

    const Millis t0 = clk.t;
    slow.busy = 250;  // one cycle takes 2.5 periods
    Millis next = task.runCycle();
    TEST_ASSERT_EQUAL_UINT32(t0 + 300, next);  // next free slot, no backlog
    TEST_ASSERT_EQUAL_UINT32(1, task.overruns());
    TEST_ASSERT_EQUAL_UINT32(2, task.skippedCycles());

    slow.busy = 0;
    clk.t = next;
    next = task.runCycle();
    TEST_ASSERT_EQUAL_UINT32(t0 + 400, next);
    TEST_ASSERT_EQUAL_INT(2, slow.runs);
    TEST_ASSERT_EQUAL_UINT32(250, slow.stats().max());
}

static void test_jitter_is_measured() {
    ManualPort port;
    Runtime plc{"plc", port};
    Counter u{plc, "u"};
    plc.every(u, 100, TaskClass::Normal);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);
    clk.t = task.runCycle() + 3;  // woke 3 ms late
    task.runCycle();
    TEST_ASSERT_EQUAL_UINT32(3, task.maxJitter());
}

static void test_priority_order_within_a_task() {
    static int order[3];
    static int pos;
    struct Rec : ControlUnit {
        Rec(Node& p, const char* n, int id) : ControlUnit(p, n), id(id) {}
        int id;
        void execute() override { order[pos++] = id; }
    };
    pos = 0;
    ManualPort port;
    Runtime plc{"plc", port};
    Rec low{plc, "low", 0}, high{plc, "high", 2}, mid{plc, "mid", 1};
    plc.every(low, 100, TaskClass::Normal, 0);
    plc.every(high, 100, TaskClass::Normal, 10);
    plc.every(mid, 100, TaskClass::Normal, 5);
    TEST_ASSERT_TRUE(plc.start());
    plc.task(TaskClass::Normal)->runCycle();
    TEST_ASSERT_EQUAL_INT(2, order[0]);
    TEST_ASSERT_EQUAL_INT(1, order[1]);
    TEST_ASSERT_EQUAL_INT(0, order[2]);
}

struct Light : ControlUnit {
    using ControlUnit::ControlUnit;
    Sensor<bool> button{this, "button"};
    Output<bool> lamp{this, "lamp", false};
    int events = 0;
    int executes = 0;
    void setup() override { watch(button); }
    void onEvent(const Events&) override {
        ++events;
        lamp = button.get();
    }
    void execute() override { ++executes; }
};

static void test_events_are_coalesced_and_event_units_do_not_poll() {
    ManualPort port;
    Runtime plc{"plc", port};
    Light light{plc, "light"};
    light.watch(light.button);
    plc.onEvents(light, TaskClass::Fast);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Fast);
    TEST_ASSERT_EQUAL_UINT32(10, task.basePeriod());  // class default

    runUntil(task, clk.t + 100);
    TEST_ASSERT_EQUAL_INT(0, light.events);
    TEST_ASSERT_EQUAL_INT(0, light.executes);

    DriverAccess::write(light.button, true);
    DriverAccess::write(light.button, false);
    DriverAccess::write(light.button, true);  // three writes, latest wins, one event
    runUntil(task, clk.t + 10);
    TEST_ASSERT_EQUAL_INT(1, light.events);
    TEST_ASSERT_TRUE(light.lamp);

    runUntil(task, clk.t + 100);
    TEST_ASSERT_EQUAL_INT(1, light.events);  // no change, no event

    light.trigger();
    runUntil(task, clk.t + 10);
    TEST_ASSERT_EQUAL_INT(2, light.events);
}

static void test_watch_sees_changes_committed_by_another_unit() {
    struct Producer : ControlUnit {
        using ControlUnit::ControlUnit;
        Variable<int> count{this, "count", 0};
        void execute() override { count = count + 1; }
    };
    ManualPort port;
    Runtime plc{"plc", port};
    Producer p{plc, "p"};
    Counter c{plc, "c"};
    c.watch(p.count);
    plc.every(p, 100, TaskClass::Normal, 10);
    plc.onEvents(c, TaskClass::Normal);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);
    task.runCycle();  // p writes, commit at the end
    TEST_ASSERT_EQUAL_INT(0, c.events);
    clk.t += 100;
    task.runCycle();  // c sees the committed change at the next cycle start
    TEST_ASSERT_EQUAL_INT(1, c.events);
    TEST_ASSERT_TRUE(c.lastEvents.changed);
    TEST_ASSERT_FALSE(c.lastEvents.triggered);
}

struct Pump : ControlUnit {
    using ControlUnit::ControlUnit;
    Output<bool> relay{this, "relay", false};
    Millis busy = 0;
    int runs = 0;
    void execute() override {
        ++runs;
        relay = true;
        clk.advance(busy);
    }
};

static void test_max_exec_time_faults_unit_and_latches_outputs() {
    ManualPort port;
    Runtime plc{"plc", port};
    Pump pump{plc, "pump"};
    Counter other{plc, "other"};
    pump.setMaxExecTime(50);
    plc.every(pump, 100, TaskClass::Normal);
    plc.every(other, 100, TaskClass::Normal);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);

    runUntil(task, clk.t + 1);
    TEST_ASSERT_TRUE(pump.relay);
    pump.busy = 80;
    runUntil(task, clk.t + 100);
    TEST_ASSERT_TRUE(pump.faulted());
    TEST_ASSERT_FALSE(pump.relay);  // latched safe, even though it wrote true this cycle
    TEST_ASSERT_TRUE(pump.relay.latched());

    const int runs = pump.runs;
    runUntil(task, clk.t + 500);
    TEST_ASSERT_EQUAL_INT(runs, pump.runs);  // disabled
    TEST_ASSERT_TRUE(other.runs > 2);        // the rest of the task keeps running
}

static void test_watchdog_faults_a_stalled_task() {
    ManualPort port;
    Runtime plc{"plc", port};
    Pump pump{plc, "pump"};
    plc.every(pump, 100, TaskClass::Normal);
    plc.setWatchdogCycles(5);
    TEST_ASSERT_TRUE(plc.start());
    ControlTask& task = *plc.task(TaskClass::Normal);

    plc.housekeeping();  // never ran yet: not supervised
    TEST_ASSERT_FALSE(task.faulted());
    runUntil(task, clk.t + 1);
    TEST_ASSERT_TRUE(pump.relay);

    clk.t = task.lastCycleEnd() + 600;  // 5 periods + 100 ms: still within the deadline
    plc.housekeeping();
    TEST_ASSERT_FALSE(task.faulted());
    clk.advance(1);
    plc.housekeeping();
    TEST_ASSERT_TRUE(task.faulted());
    TEST_ASSERT_TRUE(pump.faulted());
    TEST_ASSERT_FALSE(pump.relay);
}

static void test_housekeeping_applies_writes_to_unowned_entities() {
    ManualPort port;
    Runtime plc{"plc", port};
    Component sys{plc, "sys"};
    Setpoint<int> interval{&sys, "interval", 10, Options{.min = 1, .max = 60}};
    TEST_ASSERT_TRUE(plc.start());
    TEST_ASSERT_EQUAL_UINT8(0, interval.owner());
    TEST_ASSERT_TRUE(interval.submit("30") == WriteResult::Ok);
    TEST_ASSERT_EQUAL_INT(10, interval.get());
    plc.housekeeping();
    TEST_ASSERT_EQUAL_INT(30, interval.get());
}

static void test_start_fails_on_invalid_tree() {
    ManualPort port;
    Runtime plc{"plc", port};
    Counter a{plc, "same"}, b{plc, "same"};
    plc.every(a, 100);
    FreezeError err;
    TEST_ASSERT_FALSE(plc.start(&err));
    TEST_ASSERT_TRUE(err.code == FreezeError::Code::DuplicateName);
    TEST_ASSERT_EQUAL_INT(0, port.started);
}

static void test_stop_latches_outputs_and_calls_shutdown() {
    struct S : Pump {
        using Pump::Pump;
        bool down = false;
        void shutdown() override { down = true; }
    };
    ManualPort port;
    Runtime plc{"plc", port};
    S pump{plc, "pump"};
    plc.every(pump, 100);
    TEST_ASSERT_TRUE(plc.start());
    runUntil(*plc.task(TaskClass::Normal), clk.t + 1);
    TEST_ASSERT_TRUE(pump.relay);
    plc.stop();
    TEST_ASSERT_TRUE(pump.down);
    TEST_ASSERT_FALSE(pump.relay);
}

static void test_real_threads_with_host_port() {
    setClock(nullptr);  // real time
    std::atomic<int> runs{0};
    struct Tick : ControlUnit {
        Tick(Node& p, const char* n, std::atomic<int>& r) : ControlUnit(p, n), runs(r) {}
        std::atomic<int>& runs;
        Variable<int> n{this, "n", 0};
        void execute() override {
            n = n + 1;
            ++runs;
        }
    };
    HostPort port;
    Runtime plc{"plc", port};
    Tick tick{plc, "tick", runs};
    plc.every(tick, 20ms);
    TEST_ASSERT_TRUE(plc.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    plc.stop();
    const int n = runs.load();
    TEST_ASSERT_TRUE_MESSAGE(n >= 5 && n <= 20, "about 15 runs in 300 ms (loose: CI machines are noisy)");
    TEST_ASSERT_INT_WITHIN(1, n, tick.n.get());
}  // port joins the threads here, after stop()

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_heating_demonstrator_at_500ms);
    RUN_TEST(test_base_period_is_gcd_and_units_run_on_their_period);
    RUN_TEST(test_task_class_follows_period);
    RUN_TEST(test_overrun_skips_instead_of_catching_up);
    RUN_TEST(test_jitter_is_measured);
    RUN_TEST(test_priority_order_within_a_task);
    RUN_TEST(test_events_are_coalesced_and_event_units_do_not_poll);
    RUN_TEST(test_watch_sees_changes_committed_by_another_unit);
    RUN_TEST(test_max_exec_time_faults_unit_and_latches_outputs);
    RUN_TEST(test_watchdog_faults_a_stalled_task);
    RUN_TEST(test_housekeeping_applies_writes_to_unowned_entities);
    RUN_TEST(test_start_fails_on_invalid_tree);
    RUN_TEST(test_stop_latches_outputs_and_calls_shutdown);
    RUN_TEST(test_real_threads_with_host_port);
    return UNITY_END();
}
