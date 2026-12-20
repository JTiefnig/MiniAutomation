// Portable parts of the chip drivers.
#include <plc_core.h>
#include <drivers/ds18b20_codec.h>
#include <unity.h>

using namespace mplc;

void setUp() {}
void tearDown() {}

static void seal(uint8_t (&s)[9]) { s[8] = oneWireCrc8(s, 8); }

static void test_decode() {
    float c = 0;
    uint8_t warm[9] = {0x91, 0x01, 0x4B, 0x46, 0x7F, 0xFF, 0x0F, 0x10, 0};  // datasheet: +25.0625
    seal(warm);
    TEST_ASSERT_TRUE(decodeDs18b20(warm, c));
    TEST_ASSERT_EQUAL_FLOAT(25.0625f, c);
    uint8_t cold[9] = {0x5E, 0xFF, 0x4B, 0x46, 0x7F, 0xFF, 0x02, 0x10, 0};  // -10.125
    seal(cold);
    TEST_ASSERT_TRUE(decodeDs18b20(cold, c));
    TEST_ASSERT_EQUAL_FLOAT(-10.125f, c);
    cold[0] ^= 1;
    TEST_ASSERT_FALSE(decodeDs18b20(cold, c));  // CRC
}

static void test_rejects_power_on_value_and_empty_bus() {
    float c = 0;
    uint8_t reset[9] = {0x50, 0x05, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0};
    seal(reset);
    TEST_ASSERT_FALSE(decodeDs18b20(reset, c));
    uint8_t shorted[9] = {};
    TEST_ASSERT_FALSE(decodeDs18b20(shorted, c));
    uint8_t open[9];
    for (uint8_t& b : open) b = 0xFF;
    TEST_ASSERT_FALSE(decodeDs18b20(open, c));
}

static void test_rom_round_trip() {
    const uint8_t rom[8] = {0x28, 0xc8, 0x47, 0xfb, 0x05, 0x00, 0x00, 0x48};
    const uint64_t a = romToAddress(rom);
    TEST_ASSERT_TRUE(a == 0x28c847fb05000048ull);
    uint8_t back[8];
    addressToRom(a, back);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(rom, back, 8);
    TEST_ASSERT_EQUAL_UINT8(rom[7], oneWireCrc8(rom, 7));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_decode);
    RUN_TEST(test_rejects_power_on_value_and_empty_bus);
    RUN_TEST(test_rom_round_trip);
    return UNITY_END();
}
