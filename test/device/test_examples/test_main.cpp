// Compiles every example and the application template with the device toolchain.
#include <Arduino.h>
#include <plc.h>  // named here so that PlatformIO finds the library
#include <unity.h>

#define setup templateSetup
#define loop templateLoop
#include "../../../examples/app_template/main.cpp"
#undef setup
#undef loop

#include "../../../examples/frost_guard/frost_guard.h"
#include "../../../examples/heating/heating_controller.h"
#include "../../../examples/mixing_heating/mixing_heating.h"
#include "../../../examples/pid/pid_controller.h"
#include "../../../examples/pump/pump_controller.h"
#include "../../../examples/valve_timer/valve_timer.h"

static void test_all_examples_form_a_valid_tree() {
    static mplc::PLC root{"examples"};
    static mplc::Variable<bool> demand{&root, "demand"};
    static HeatingController heating{root, "heating"};
    static ValveTimer valve{root, "valve"};
    static PumpController pump{root, "pump", demand};
    static PidController pid{root, "pid"};
    static FrostGuard guard{root, "guard", demand};
    static MixingHeating circuit{root, "circuit"};
    mplc::Registry registry;
    TEST_ASSERT_TRUE(registry.freeze(root));
}

void setup() {
    delay(2000);
    UNITY_BEGIN();
    RUN_TEST(test_all_examples_form_a_valid_tree);
    UNITY_END();
}
void loop() {}
