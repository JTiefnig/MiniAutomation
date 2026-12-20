// Menu model, button decoding and on-device commissioning.
#include <plc_core.h>
#include <unity.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace mplc;

struct FakeClock : Clock {
    Millis t = 1000;
    Millis nowMs() const override { return t; }
};
static FakeClock clk;

struct ManualPort : TaskPort {
    bool startTask(const TaskSpec&, void (*)(void*), void*) override { return true; }
    void sleepUntil(Millis) override {}
};

struct NullStore : KvStore {
    size_t load(const char*, void*, size_t) override { return 0; }
    bool save(const char*, const void*, size_t) override { return true; }
    bool clear() override { return true; }
};

struct FakeTemps : Driver {
    std::map<uint64_t, float> temps;
    const char* id() const override { return "temps"; }
    bool supports(Role r, ValueKind k) const override { return r == Role::Sensor && k == ValueKind::Float; }
    size_t scan(FoundDevice* o, size_t max) override {
        size_t n = 0;
        for (auto& t : temps) {
            if (n < max) o[n++] = {t.first, t.second, true};
        }
        return n;
    }
    BindError attach(uint64_t, Role) override { return BindError::Ok; }
    bool read(uint64_t a, float& v, Quality& q) override {
        q = temps.count(a) ? Quality::Good : Quality::Invalid;
        if (temps.count(a)) v = temps[a];
        return true;
    }
};

enum class Mode { Off, Auto, Heat };
PLC_ENUM_NAMES(Mode, "off", "auto", "heat")

struct Unit : ControlUnit {
    using ControlUnit::ControlUnit;
    Sensor<float> temp{this, "temp", Options{.unit = "°C", .ui = true}};
    Setpoint<float> target{this, "target", 21.0f,
                           Options{.unit = "°C", .min = 5, .max = 30, .step = 0.1f, .ui = true}};
    Setpoint<Mode> mode{this, "mode", Mode::Auto, Options{.ui = true}};
    Setpoint<bool> on{this, "on", false, Options{.ui = true}};
    Setpoint<Text<16>> pw{this, "pw", "hunter2", Options{.ui = true, .secret = true}};
    Setpoint<int> hidden{this, "hidden", 1};
    Setpoint<int> open{this, "open", 5, Options{.ui = true}};
};

struct Rig {
    ManualPort port;
    Runtime plc{"plc", port};
    Component empty{plc, "empty"};
    Variable<int> internal{&empty, "internal", 0};
    Unit u{plc, "u"};
    NullStore store;
    FakeTemps temps;
    BindingManager io{store};
    Menu menu{plc, io, "Test"};
    Screen s;

    Rig() {
        io.addDriver(temps);
        plc.addService(io, {}, 20);
        plc.every(u, 500);
        temps.temps = {{11, 20.0f}, {22, 25.0f}};
        TEST_ASSERT_TRUE(plc.start());
    }
    void cycle() {
        clk.t += 500;
        io.poll();
        plc.task(TaskClass::Normal)->runCycle();
        menu.render(s);
    }
    void keys(const char* k) {  // d, u, e, b
        for (; *k; ++k) {
            menu.key(*k == 'd' ? Key::Down : *k == 'u' ? Key::Up : *k == 'e' ? Key::Enter : Key::Back);
            menu.render(s);
        }
    }
    std::string selected() { return s.selected < 0 ? "" : s.row[s.selected]; }
    /// Moves down until the selected row starts with text.
    void select(const char* text) {
        for (int i = 0; i < 40; ++i) {
            if (selected().compare(0, std::strlen(text), text) == 0) return;
            keys("d");
        }
        TEST_FAIL_MESSAGE(text);
    }
    void openUnit() {
        keys("d");
        select("u ");
        keys("e");
    }
};

static size_t columnsOf(const char* s) {
    size_t n = 0;
    for (; *s; ++s) n += (static_cast<unsigned char>(*s) & 0xC0) != 0x80;
    return n;
}

static void test_overview_shows_live_values() {
    Rig r;
    r.cycle();
    TEST_ASSERT_EQUAL_STRING("Test", r.s.title);
    TEST_ASSERT_EQUAL(-1, r.s.selected);
    TEST_ASSERT_EQUAL_STRING("temp    unconfigured", r.s.row[0]);
    TEST_ASSERT_EQUAL_STRING("target          21°C", r.s.row[1]);
    TEST_ASSERT_EQUAL_STRING("mode            auto", r.s.row[2]);
    TEST_ASSERT_EQUAL_STRING("pw              ****", r.s.row[4]);
    TEST_ASSERT_EQUAL_STRING("open               5", r.s.row[5]);
}

static void test_tree_hides_what_has_no_ui() {
    Rig r;
    r.keys("d");
    TEST_ASSERT_EQUAL_STRING("Menu", r.s.title);
    TEST_ASSERT_EQUAL_STRING("< back", r.s.row[0]);
    TEST_ASSERT_EQUAL_STRING("u                  >", r.s.row[1]);
    TEST_ASSERT_EQUAL_STRING("Hardware           >", r.s.row[2]);
    TEST_ASSERT_EQUAL_STRING("Messages           >", r.s.row[3]);
    TEST_ASSERT_EQUAL_STRING("", r.s.row[4]);
    r.keys("u");  // wraps to the last row
    TEST_ASSERT_EQUAL(3, r.s.selected);
    r.keys("d");
    TEST_ASSERT_EQUAL(0, r.s.selected);
}

static void test_edit_number() {
    Rig r;
    r.openUnit();
    r.select("target");
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("21 °C", r.s.row[2]);
    r.keys("uuu");
    TEST_ASSERT_EQUAL_STRING("21.3 °C", r.s.row[2]);  // no 21.30000001
    r.keys("e");
    TEST_ASSERT_EQUAL_FLOAT(21.0f, r.u.target);  // applied by the owning task
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(21.3f, r.u.target);
    r.keys("eub");  // back cancels
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(21.3f, r.u.target);
}

static void test_numbers_stop_at_the_limit_then_wrap() {
    Rig r;
    r.u.target.submit("29.95");
    r.cycle();
    r.openUnit();
    r.select("target");
    r.keys("eu");
    TEST_ASSERT_EQUAL_STRING("30 °C", r.s.row[2]);
    r.keys("u");
    TEST_ASSERT_EQUAL_STRING("5 °C", r.s.row[2]);
    r.keys("d");
    TEST_ASSERT_EQUAL_STRING("30 °C", r.s.row[2]);
    r.keys("b");
    r.select("open");  // no limits: no wrapping
    r.keys("edddddd");
    TEST_ASSERT_EQUAL_STRING("-1 ", r.s.row[2]);
    r.keys("e");
    r.cycle();
    TEST_ASSERT_EQUAL(-1, r.u.open);
}

static void test_edit_enum_and_bool() {
    Rig r;
    r.openUnit();
    r.select("mode");
    r.keys("ed");
    TEST_ASSERT_EQUAL_STRING("heat ", r.s.row[2]);
    r.keys("de");
    r.cycle();
    TEST_ASSERT_TRUE(r.u.mode == Mode::Off);
    r.select("on ");
    r.keys("ede");
    r.cycle();
    TEST_ASSERT_TRUE(r.u.on);
}

static void test_read_only_and_secret_rows_do_not_open() {
    Rig r;
    r.openUnit();
    r.select("temp");
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("u", r.s.title);
    r.select("pw");
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("u", r.s.title);
}

static void test_idle_returns_and_drops_the_edit() {
    Rig r;
    r.openUnit();
    r.select("target");
    r.keys("eu");
    clk.t += Menu::kIdleTimeout;
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("Test", r.s.title);
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(21.0f, r.u.target);
}

static void openChannel(Rig& r) {
    r.keys("d");
    r.select("Hardware");
    r.keys("e");
    r.select("u/temp");
    r.keys("e");
}

static void test_assign_sensor_from_the_device() {
    Rig r;
    r.keys("d");
    r.select("Hardware");
    r.keys("e");
    r.select("u/temp");
    TEST_ASSERT_EQUAL_STRING("u/temp            --", r.selected().c_str());
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("temps 11        20.0", r.s.row[2]);
    r.temps.temps[22] = 31.5f;  // warmed by hand: the list follows
    clk.t += Menu::kRescan;
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("temps 22        31.5", r.s.row[3]);
    r.select("temps 22");
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("Label number", r.s.title);
    r.keys("ddde");
    TEST_ASSERT_EQUAL_STRING("u/temp            #3", r.selected().c_str());
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(31.5f, r.u.temp);
    TEST_ASSERT_TRUE(r.u.temp.quality() == Quality::Good);

    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("temps 22       31.5*", r.s.row[3]);  // in use
    r.select("unassign");
    r.keys("e");
    r.cycle();
    TEST_ASSERT_TRUE(r.u.temp.quality() == Quality::Unconfigured);
    r.keys("e");
    r.select("unassign");
    r.keys("e");  // nothing bound: harmless
    TEST_ASSERT_EQUAL_STRING("Hardware", r.s.title);
}

static void test_cursor_stays_on_its_device() {
    Rig r;
    openChannel(r);
    r.select("temps 22");
    r.temps.temps[5] = 1.0f;  // appears above
    clk.t += Menu::kRescan;
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("temps 22        25.0", r.selected().c_str());
    r.temps.temps.erase(22);
    clk.t += Menu::kRescan;
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("< back", r.selected().c_str());
}

static void test_messages() {
    Rig r;
    r.menu.notify("a long message that does not fit", 3000);
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("! a long message tha", r.s.row[6]);
    clk.t += 3000;
    r.menu.render(r.s);
    TEST_ASSERT_EQUAL_STRING("", r.s.row[6]);
    for (int i = 0; i < 10; ++i) r.menu.notify(i == 9 ? "last" : "other", 1);
    clk.t += 120000;
    r.keys("d");
    r.select("Messages");
    r.keys("e");
    TEST_ASSERT_EQUAL_STRING("last              2m", r.s.row[1]);
    r.keys("u");  // ninth row: eight messages and "back", scrolled
    TEST_ASSERT_EQUAL(6, r.s.selected);
}

static void test_rows_never_exceed_the_screen() {
    Rig r;
    r.temps.temps[0xFFFFFFFFFFFFFFFEull] = -123.4f;
    const char* walk = "dedddddddebdddeddeeddebbbddeddddde";
    for (int round = 0; round < 5; ++round) {
        for (const char* k = walk; *k; ++k) {
            r.keys(std::string(1, *k).c_str());
            r.cycle();
            TEST_ASSERT_TRUE(columnsOf(r.s.title) <= Screen::kCols);
            for (const auto& row : r.s.row) TEST_ASSERT_TRUE(columnsOf(row) <= Screen::kCols - 1);
        }
    }
}

struct CountingDisplay : Display {
    bool present = true;
    int draws = 0;
    bool begin() override { return present; }
    void draw(const Screen&) override { ++draws; }
};

static void test_service_draws_only_changes() {
    Rig r;
    CountingDisplay d;
    UiService ui(r.menu, d);
    ui.begin(r.plc);
    for (int i = 0; i < 5; ++i) ui.poll();
    TEST_ASSERT_EQUAL(1, d.draws);
    ui.key(Key::Down);
    ui.poll();
    ui.poll();
    TEST_ASSERT_EQUAL(2, d.draws);

    CountingDisplay none;
    none.present = false;
    UiService off(r.menu, none);
    TEST_ASSERT_TRUE(off.begin(r.plc));  // the device runs without a display
    off.poll();
    TEST_ASSERT_EQUAL(0, none.draws);
}

static Button::Event hold(Button& b, Millis ms) {
    Button::Event last = Button::Event::None;
    for (Millis t = 0; t < ms; t += 10) {
        const Button::Event e = b.update(true);
        if (e != Button::Event::None) last = e;
        clk.t += 10;
    }
    return last;
}

static void test_button() {
    Button b;
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::None);
    hold(b, 10);
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::None);  // bounce
    hold(b, 100);
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::Short);
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::None);
    TEST_ASSERT_TRUE(hold(b, 1000) == Button::Event::None);
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::Long);
    TEST_ASSERT_TRUE(hold(b, 5000) == Button::Event::Hold3s);
    TEST_ASSERT_TRUE(hold(b, 6000) == Button::Event::Hold10s);
    TEST_ASSERT_TRUE(b.update(false) == Button::Event::None);  // a hold is not also a press
}

void setUp() {
    clk.t = 1000;
    setClock(&clk);
}
void tearDown() { setClock(nullptr); }

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_overview_shows_live_values);
    RUN_TEST(test_tree_hides_what_has_no_ui);
    RUN_TEST(test_edit_number);
    RUN_TEST(test_numbers_stop_at_the_limit_then_wrap);
    RUN_TEST(test_edit_enum_and_bool);
    RUN_TEST(test_read_only_and_secret_rows_do_not_open);
    RUN_TEST(test_idle_returns_and_drops_the_edit);
    RUN_TEST(test_assign_sensor_from_the_device);
    RUN_TEST(test_cursor_stays_on_its_device);
    RUN_TEST(test_messages);
    RUN_TEST(test_rows_never_exceed_the_screen);
    RUN_TEST(test_service_draws_only_changes);
    RUN_TEST(test_button);
    return UNITY_END();
}
