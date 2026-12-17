// HeatingController under the real runtime, driven by a fake clock.
#include <plc_core.h>
#include <unity.h>

#include "../../../examples/heating/heating_controller.h"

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

struct Fixture {
    ManualPort port;
    Runtime plc{"plc", port};
    HeatingController ctrl{plc, "heating"};
    ControlTask* task = nullptr;

    Fixture() {
        plc.every(ctrl, 500ms);
        TEST_ASSERT_TRUE(plc.start());
        task = plc.task(TaskClass::Normal);
    }
    void reading(float t, Quality q = Quality::Good) { DriverAccess::write(ctrl.temperature, t, q); }
    void cycle() { clk.t = task->runCycle(); }
};

void setUp() {
    clk.t = 0;
    setClock(&clk);
}
void tearDown() { setClock(nullptr); }

static void test_hysteresis() {
    Fixture f;
    const float temps[] = {19.0f, 20.8f, 21.4f, 21.6f, 21.0f, 20.6f, 20.4f};
    const bool expected[] = {true, true, true, false, false, false, true};
    for (size_t i = 0; i < sizeof temps / sizeof temps[0]; ++i) {
        f.reading(temps[i]);
        f.cycle();
        TEST_ASSERT_EQUAL_MESSAGE(expected[i], f.ctrl.heating.get(), "relay state");
    }
}

static void test_no_reading_means_off() {
    Fixture f;
    f.cycle();  // sensor still Unconfigured
    TEST_ASSERT_FALSE(f.ctrl.heating);
    f.reading(15.0f);
    f.cycle();
    TEST_ASSERT_TRUE(f.ctrl.heating);
    f.reading(15.0f, Quality::Invalid);  // bus error
    f.cycle();
    TEST_ASSERT_FALSE(f.ctrl.heating);
}

static void test_modes_and_remote_target() {
    Fixture f;
    f.reading(20.0f);
    TEST_ASSERT_TRUE(f.ctrl.mode.submit("off") == WriteResult::Ok);
    f.cycle();
    TEST_ASSERT_FALSE(f.ctrl.heating);
    f.ctrl.mode.submit("heat");
    f.cycle();
    TEST_ASSERT_TRUE(f.ctrl.heating);
    f.ctrl.mode.submit("auto");
    f.ctrl.target.submit("18");
    f.cycle();
    TEST_ASSERT_FALSE(f.ctrl.heating);
    TEST_ASSERT_TRUE(f.ctrl.target.submit("40") == WriteResult::OutOfRange);
}

static void test_exposure() {
    Fixture f;
    TEST_ASSERT_TRUE(f.ctrl.temperature.ha());
    TEST_ASSERT_TRUE(f.ctrl.heating.ha());
    TEST_ASSERT_TRUE(f.ctrl.hysteresis.mqtt());
    TEST_ASSERT_FALSE(f.ctrl.hysteresis.ha());
    TEST_ASSERT_TRUE(f.ctrl.target.persist());
    TEST_ASSERT_EQUAL_PTR(&f.ctrl.mode, f.plc.registry().find("plc/heating/mode"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_hysteresis);
    RUN_TEST(test_no_reading_means_off);
    RUN_TEST(test_modes_and_remote_target);
    RUN_TEST(test_exposure);
    return UNITY_END();
}
