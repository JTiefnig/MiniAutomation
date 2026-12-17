// On-target check of the portable core: FreeRTOS locks, esp_timer clock, codec on newlib.
// CI only compiles it:  pio test -e esp32doit-devkit-v1 --without-uploading --without-testing
// With a board attached: pio test -e esp32doit-devkit-v1 -f device/test_core
#include <Arduino.h>
#include <plc_core.h>
#include <unity.h>

using namespace mplc;

enum class Mode { Off, Auto };
PLC_ENUM_NAMES(Mode, "off", "auto")

void setUp() {}
void tearDown() {}

static void test_entities_on_target() {
    Node root{"plc"};
    Component heating{root, "heating"};
    Sensor<float> temp{&heating, "temperature", Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    Setpoint<float> target{&heating, "target", 21.0f, Options{.min = 5, .max = 30, .ha = true}};
    Output<bool> relay{&heating, "relay", false};
    Status<Mode> mode{&heating, "mode", Mode::Off};
    Setpoint<Text<32>> name{&heating, "name", "boiler"};  // mutex-backed

    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));
    TEST_ASSERT_EQUAL_PTR(&target, reg.find("plc/heating/target"));

    DriverAccess::write(temp, 19.5f);
    relay = temp < target;
    TEST_ASSERT_TRUE(relay);
    mode = Mode::Auto;

    char buf[32];
    TEST_ASSERT_TRUE(temp.encode(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("19.5", buf);
    TEST_ASSERT_TRUE(mode.encode(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("auto", buf);
    TEST_ASSERT_TRUE(target.submit("22.5") == WriteResult::Ok);
    TEST_ASSERT_TRUE(target.applyPending());
    TEST_ASSERT_EQUAL_FLOAT(22.5f, target.get());
    TEST_ASSERT_TRUE(name.submit("buffer") == WriteResult::Ok);
    TEST_ASSERT_TRUE(name.applyPending());
    TEST_ASSERT_TRUE(name.get() == "buffer");
}

static void test_clock_advances() {
    const Millis a = now();
    delay(20);
    TEST_ASSERT_UINT32_WITHIN(10, 20, now() - a);
}

void setup() {
    delay(2000);  // give the serial monitor time to attach
    UNITY_BEGIN();
    RUN_TEST(test_entities_on_target);
    RUN_TEST(test_clock_advances);
    UNITY_END();
}

void loop() {}
