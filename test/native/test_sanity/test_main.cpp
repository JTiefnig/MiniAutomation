// Host test smoke check: proves the native env and Unity run.
// Real core tests live next to this folder (test/native/test_*).
#include <unity.h>

void setUp() {}
void tearDown() {}

static void test_toolchain_is_cpp17() {
    TEST_ASSERT_TRUE(__cplusplus >= 201703L);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_toolchain_is_cpp17);
    return UNITY_END();
}
