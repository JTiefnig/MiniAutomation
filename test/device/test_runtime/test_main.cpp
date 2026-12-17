// Runtime on FreeRTOS: a 50 ms unit must run on time with low jitter.
// CI only compiles it; with a board: pio test -e esp32doit-devkit-v1 -f device/test_runtime
#include <Arduino.h>
#include <plc.h>
#include <unity.h>

using namespace std::chrono_literals;

struct Blink : mplc::ControlUnit {
    using ControlUnit::ControlUnit;
    mplc::Output<bool> led{this, "led", false};
    mplc::Variable<int> count{this, "count", 0};
    void execute() override {
        led = !led;
        count = count + 1;
    }
};

static mplc::PLC plc{"plc"};
static Blink blink{plc, "blink"};

void setUp() {}
void tearDown() {}

static void test_unit_runs_on_schedule() {
    plc.every(blink, 50ms);
    TEST_ASSERT_TRUE(plc.start());
    delay(1000);
    const int n = blink.count.get();
    TEST_ASSERT_INT_WITHIN(2, 20, n);
    mplc::ControlTask* task = plc.task(mplc::TaskClass::Fast);
    TEST_ASSERT_NOT_NULL(task);
    TEST_ASSERT_EQUAL_UINT32(0, task->overruns());
    TEST_ASSERT_TRUE_MESSAGE(task->maxJitter() < 10, "jitter under 10 ms");
    TEST_ASSERT_FALSE(task->faulted());
}

void setup() {
    delay(2000);  // give the serial monitor time to attach
    UNITY_BEGIN();
    RUN_TEST(test_unit_runs_on_schedule);
    UNITY_END();
}

void loop() {}
