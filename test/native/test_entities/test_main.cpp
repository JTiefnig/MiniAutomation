#include <plc_core.h>
#include <unity.h>

#include <type_traits>
#include <utility>

using namespace mplc;

enum class Mode { Off, Auto, Manual };
PLC_ENUM_NAMES(Mode, "off", "auto", "manual")

struct FakeClock : Clock {
    Millis t = 1000;
    Millis nowMs() const override { return t; }
};
static FakeClock fakeClock;

void setUp() { setClock(&fakeClock); }
void tearDown() { setClock(nullptr); }

// ---- compile-time role rules ----------------------------------------------------

template <class E, class V, class = void>
struct CanSet : std::false_type {};
template <class E, class V>
struct CanSet<E, V, decltype(std::declval<E&>().set(std::declval<V>()), void())> : std::true_type {};

template <class E, class V, class = void>
struct CanAssign : std::false_type {};
template <class E, class V>
struct CanAssign<E, V, decltype(std::declval<E&>() = std::declval<V>(), void())> : std::true_type {};

static_assert(!CanSet<Sensor<float>, float>::value, "logic cannot write a Sensor");
static_assert(!CanAssign<Sensor<float>, float>::value, "logic cannot assign a Sensor");
static_assert(CanSet<Variable<float>, float>::value, "");
static_assert(CanSet<Setpoint<float>, float>::value, "");
static_assert(CanAssign<Output<bool>, bool>::value, "");
static_assert(CanAssign<Status<Mode>, Mode>::value, "");

// ---- the Heating unit from the plan, minus ControlUnit (Phase 2) ----------------

class Heating : public Component {
public:
    using Component::Component;
    Sensor<float> temperature{this, "temperature", Options{.unit = "°C", .deadband = 0.1f, .ha = true}};
    Setpoint<float> target{this, "target", 21.0f, Options{.min = 5, .max = 30, .ha = true}};
    Output<bool> heating{this, "heating", /*safeValue*/ false, Options{.ha = true}};
    Variable<float> demand{this, "demand", 0.0f};

    void execute() {
        demand = target - temperature;
        heating = demand > 0.5f || (heating && demand > -0.5f);
    }
};

static void test_heating_example_logic() {
    Node root{"plc"};
    Heating h{root, "heating1"};
    DriverAccess::write(h.temperature, 19.0f);
    h.execute();
    TEST_ASSERT_TRUE(h.heating);
    DriverAccess::write(h.temperature, 21.3f);  // inside hysteresis: stays on
    h.execute();
    TEST_ASSERT_TRUE(h.heating);
    DriverAccess::write(h.temperature, 21.6f);
    h.execute();
    TEST_ASSERT_FALSE(h.heating);
}

// ---- behaviour ------------------------------------------------------------------

static void test_variable_set_get_version() {
    Node root{"plc"};
    Variable<int> v{&root, "v", 5};
    TEST_ASSERT_EQUAL_INT(5, v.get());
    TEST_ASSERT_EQUAL_UINT32(0, v.version());
    TEST_ASSERT_TRUE(v.quality() == Quality::Good);

    fakeClock.t = 2000;
    v = 6;
    TEST_ASSERT_EQUAL_INT(6, v);
    TEST_ASSERT_EQUAL_UINT32(1, v.version());
    TEST_ASSERT_EQUAL_UINT32(2000, v.lastUpdate());
    TEST_ASSERT_TRUE(v.takeChanged());
    TEST_ASSERT_FALSE(v.takeChanged());

    v = 6;  // same value: timestamp refreshes, no change
    TEST_ASSERT_EQUAL_UINT32(1, v.version());
    TEST_ASSERT_FALSE(v.takeChanged());
}

static void test_deadband() {
    Node root{"plc"};
    Sensor<float> t{&root, "t", Options{.deadband = 0.5f}};
    DriverAccess::write(t, 20.0f);
    const uint32_t v0 = t.version();
    DriverAccess::write(t, 20.3f);
    TEST_ASSERT_EQUAL_UINT32(v0, t.version());  // below the band
    TEST_ASSERT_EQUAL_FLOAT(20.3f, t.get());    // but the value is current
    DriverAccess::write(t, 20.6f);              // 0.6 from the last significant 20.0
    TEST_ASSERT_EQUAL_UINT32(v0 + 1, t.version());
}

static void test_sensor_quality() {
    Node root{"plc"};
    Sensor<float> t{&root, "t"};
    TEST_ASSERT_TRUE(t.quality() == Quality::Unconfigured);
    DriverAccess::write(t, 20.0f);
    TEST_ASSERT_TRUE(t.quality() == Quality::Good);
    const uint32_t v = t.version();
    DriverAccess::setQuality(t, Quality::Invalid);
    TEST_ASSERT_TRUE(t.quality() == Quality::Invalid);
    TEST_ASSERT_EQUAL_UINT32(v + 1, t.version());
    TEST_ASSERT_EQUAL_FLOAT(20.0f, t.get());
    Sample<float> s = t.sample();
    TEST_ASSERT_TRUE(s.quality == Quality::Invalid);
    TEST_ASSERT_EQUAL_FLOAT(20.0f, s.value);
}

static void test_setpoint_remote_write_goes_through_pending() {
    Node root{"plc"};
    Setpoint<float> sp{&root, "sp", 21.0f, Options{.min = 5, .max = 30}};
    TEST_ASSERT_TRUE(sp.access() == Access::ReadWrite);

    TEST_ASSERT_TRUE(sp.submit("22.5") == WriteResult::Ok);
    TEST_ASSERT_EQUAL_FLOAT(21.0f, sp.get());  // not applied mid-cycle
    TEST_ASSERT_TRUE(sp.hasPending());
    TEST_ASSERT_TRUE(sp.applyPending());
    TEST_ASSERT_EQUAL_FLOAT(22.5f, sp.get());
    TEST_ASSERT_FALSE(sp.applyPending());

    TEST_ASSERT_TRUE(sp.submit("31") == WriteResult::OutOfRange);
    TEST_ASSERT_TRUE(sp.submit("warm") == WriteResult::ParseError);
    TEST_ASSERT_EQUAL_UINT32(2, sp.rejectedWrites());
    TEST_ASSERT_FALSE(sp.hasPending());
    TEST_ASSERT_EQUAL_FLOAT(22.5f, sp.get());
}

static void test_setpoint_local_write_clamps() {
    Node root{"plc"};
    Setpoint<int> sp{&root, "sp", 10, Options{.min = 0, .max = 100}};
    sp = 150;
    TEST_ASSERT_EQUAL_INT(100, sp.get());
    sp = -3;
    TEST_ASSERT_EQUAL_INT(0, sp.get());
}

static void test_read_only_roles_reject_remote_writes() {
    Node root{"plc"};
    Sensor<float> s{&root, "s"};
    Output<bool> o{&root, "o", false};
    Status<Mode> st{&root, "st", Mode::Off};
    Variable<int> v{&root, "v"};
    TEST_ASSERT_TRUE(s.submit("1") == WriteResult::NotWritable);
    TEST_ASSERT_TRUE(o.submit("ON") == WriteResult::NotWritable);
    TEST_ASSERT_TRUE(st.submit("auto") == WriteResult::NotWritable);
    TEST_ASSERT_TRUE(v.submit("1") == WriteResult::NotWritable);
    TEST_ASSERT_FALSE(o.get());
}

static void test_output_safe_value() {
    Node root{"plc"};
    Output<float> valve{&root, "valve", 0.0f, Options{.min = 0, .max = 100}};
    TEST_ASSERT_EQUAL_FLOAT(0.0f, valve.get());  // starts at its safe value
    valve = 70.0f;
    valve.forceSafe();
    TEST_ASSERT_EQUAL_FLOAT(0.0f, valve.get());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, valve.safeValue());
}

static void test_status_enum() {
    Node root{"plc"};
    Status<Mode> st{&root, "mode", Mode::Off};
    TEST_ASSERT_TRUE(st.kind() == ValueKind::Enum);
    st = Mode::Auto;
    char buf[16];
    TEST_ASSERT_TRUE(st.encode(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("auto", buf);
    size_t n = 0;
    const char* const* names = st.enumNames(n);
    TEST_ASSERT_EQUAL_UINT(3, n);
    TEST_ASSERT_EQUAL_STRING("manual", names[2]);
}

static void test_enum_setpoint_and_text() {
    Node root{"plc"};
    Setpoint<Mode> mode{&root, "mode", Mode::Off};
    TEST_ASSERT_TRUE(mode.submit("manual") == WriteResult::Ok);
    mode.applyPending();
    TEST_ASSERT_TRUE(mode.get() == Mode::Manual);
    TEST_ASSERT_TRUE(mode.submit("boost") == WriteResult::ParseError);

    Setpoint<Text<16>> name{&root, "name", "boiler"};
    TEST_ASSERT_TRUE(name.kind() == ValueKind::Text);
    TEST_ASSERT_TRUE(name.submit("buffer tank") == WriteResult::Ok);
    name.applyPending();
    TEST_ASSERT_TRUE(name.get() == "buffer tank");
    TEST_ASSERT_TRUE(name.submit("a name longer than sixteen") == WriteResult::ParseError);
}

static void test_secret_access() {
    Node root{"plc"};
    Setpoint<Text<32>> pw{&root, "password", "", Options{.secret = true}};
    TEST_ASSERT_TRUE(pw.access() == Access::WriteOnly);
    TEST_ASSERT_TRUE(pw.acceptsRemoteWrites());
    TEST_ASSERT_TRUE(pw.isSecret());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_heating_example_logic);
    RUN_TEST(test_variable_set_get_version);
    RUN_TEST(test_deadband);
    RUN_TEST(test_sensor_quality);
    RUN_TEST(test_setpoint_remote_write_goes_through_pending);
    RUN_TEST(test_setpoint_local_write_clamps);
    RUN_TEST(test_read_only_roles_reject_remote_writes);
    RUN_TEST(test_output_safe_value);
    RUN_TEST(test_status_enum);
    RUN_TEST(test_enum_setpoint_and_text);
    RUN_TEST(test_secret_access);
    return UNITY_END();
}
