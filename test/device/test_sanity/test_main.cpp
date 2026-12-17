// On-target smoke test. CI only compiles it (no board attached):
//   pio test -e esp32doit-devkit-v1 --without-uploading --without-testing
#include <Arduino.h>
#include <unity.h>

void setUp() {}
void tearDown() {}

static void test_toolchain_is_cpp17() {
    TEST_ASSERT_TRUE(__cplusplus >= 201703L);
}

void setup() {
    delay(2000);  // give the serial monitor time to attach
    UNITY_BEGIN();
    RUN_TEST(test_toolchain_is_cpp17);
    UNITY_END();
}

void loop() {}
