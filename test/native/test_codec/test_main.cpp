#include <plc_core.h>
#include <unity.h>

#include <cstdint>
#include <cstring>

using namespace mplc;

enum class Mode { Off, Auto, Manual };
PLC_ENUM_NAMES(Mode, "off", "auto", "manual")

enum class Unnamed { A, B };

void setUp() {}
void tearDown() {}

template <class T>
static bool roundTrip(const T& v, const char* expectedText) {
    char buf[64];
    if (!codec::encode(v, buf, sizeof buf)) return false;
    if (std::strcmp(buf, expectedText) != 0) return false;
    T back{};
    return codec::decode(buf, back) && back == v;
}

static void test_bool() {
    bool b = false;
    for (const char* s : {"on", "ON", "true", "True", "1", "  on  "}) {
        b = false;
        TEST_ASSERT_TRUE_MESSAGE(codec::decode(s, b), s);
        TEST_ASSERT_TRUE(b);
    }
    for (const char* s : {"off", "OFF", "false", "0"}) {
        b = true;
        TEST_ASSERT_TRUE_MESSAGE(codec::decode(s, b), s);
        TEST_ASSERT_FALSE(b);
    }
    b = true;
    for (const char* s : {"", "yes", "2", "onn", "o n"}) {
        TEST_ASSERT_FALSE_MESSAGE(codec::decode(s, b), s);
        TEST_ASSERT_TRUE(b);  // unchanged on failure
    }
    TEST_ASSERT_TRUE(roundTrip(true, "ON"));
    TEST_ASSERT_TRUE(roundTrip(false, "OFF"));
}

static void test_integers() {
    TEST_ASSERT_TRUE(roundTrip<int>(-42, "-42"));
    TEST_ASSERT_TRUE(roundTrip<uint32_t>(4000000000u, "4000000000"));
    TEST_ASSERT_TRUE(roundTrip<int64_t>(INT64_MIN, "-9223372036854775808"));

    int8_t i8 = 5;
    TEST_ASSERT_FALSE(codec::decode("128", i8));
    TEST_ASSERT_FALSE(codec::decode("-129", i8));
    TEST_ASSERT_TRUE(codec::decode("-128", i8));
    TEST_ASSERT_EQUAL_INT(-128, i8);

    uint16_t u16 = 7;
    TEST_ASSERT_FALSE(codec::decode("-1", u16));
    TEST_ASSERT_FALSE(codec::decode("65536", u16));
    TEST_ASSERT_EQUAL_UINT(7, u16);

    int v = 3;
    for (const char* s : {"", "abc", "12abc", "1.5", "99999999999999999999"}) {
        TEST_ASSERT_FALSE_MESSAGE(codec::decode(s, v), s);
    }
    TEST_ASSERT_EQUAL_INT(3, v);
    TEST_ASSERT_TRUE(codec::decode(" 17 ", v));
    TEST_ASSERT_EQUAL_INT(17, v);
}

static void test_floats() {
    TEST_ASSERT_TRUE(roundTrip(21.5f, "21.5"));
    TEST_ASSERT_TRUE(roundTrip(0.1f, "0.1"));
    TEST_ASSERT_TRUE(roundTrip(-3.0f, "-3"));

    float f = 1.0f;
    for (const char* s : {"", "nan", "inf", "-inf", "1e40", "21,5", "21.5C"}) {
        TEST_ASSERT_FALSE_MESSAGE(codec::decode(s, f), s);
    }
    TEST_ASSERT_EQUAL_FLOAT(1.0f, f);
    TEST_ASSERT_TRUE(codec::decode("1e3", f));
    TEST_ASSERT_EQUAL_FLOAT(1000.0f, f);

    char small[3];
    TEST_ASSERT_FALSE(codec::encode(21.5f, small, sizeof small));
}

static void test_text() {
    Text<8> t;
    TEST_ASSERT_TRUE(codec::decode("boiler", t));
    TEST_ASSERT_EQUAL_STRING("boiler", t.c_str());
    TEST_ASSERT_FALSE(codec::decode("much too long", t));  // rejected, not truncated
    TEST_ASSERT_EQUAL_STRING("boiler", t.c_str());

    Text<4> truncated;
    TEST_ASSERT_FALSE(truncated.assign("abcdef"));
    TEST_ASSERT_EQUAL_STRING("abcd", truncated.c_str());
    TEST_ASSERT_TRUE(truncated.assign("ab"));
    TEST_ASSERT_TRUE(truncated == "ab");

    char buf[4];
    TEST_ASSERT_FALSE(codec::encode(Text<8>("boiler"), buf, sizeof buf));
}

static void test_enum() {
    TEST_ASSERT_TRUE(roundTrip(Mode::Auto, "auto"));
    Mode m = Mode::Off;
    TEST_ASSERT_TRUE(codec::decode("MANUAL", m));
    TEST_ASSERT_TRUE(m == Mode::Manual);
    TEST_ASSERT_FALSE(codec::decode("heat", m));
    TEST_ASSERT_FALSE(codec::decode("1", m));
    TEST_ASSERT_TRUE(m == Mode::Manual);

    char buf[16];
    TEST_ASSERT_FALSE(codec::encode(static_cast<Mode>(7), buf, sizeof buf));

    static_assert(codec::hasCodec<Mode>(), "named enum has a codec");
    static_assert(!codec::hasCodec<Unnamed>(), "enum without names has none");
    Unnamed u = Unnamed::A;
    TEST_ASSERT_FALSE(codec::decode("A", u));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_bool);
    RUN_TEST(test_integers);
    RUN_TEST(test_floats);
    RUN_TEST(test_text);
    RUN_TEST(test_enum);
    return UNITY_END();
}
