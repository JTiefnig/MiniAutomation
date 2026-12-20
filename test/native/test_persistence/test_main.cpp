// Persistence service and local console with an in-memory store.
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

struct MemoryStore : KvStore {
    std::map<std::string, std::vector<uint8_t>> data;
    int saves = 0;
    bool failSave = false;
    size_t load(const char* key, void* buf, size_t len) override {
        auto it = data.find(key);
        if (it == data.end() || it->second.size() > len) return 0;
        std::memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }
    bool save(const char* key, const void* d, size_t len) override {
        if (failSave) return false;
        ++saves;
        const uint8_t* p = static_cast<const uint8_t*>(d);
        data[key].assign(p, p + len);
        return true;
    }
    bool clear() override {
        data.clear();
        return true;
    }
};

enum class Mode { Off, Auto, Heat };
PLC_ENUM_NAMES(Mode, "off", "auto", "heat")
enum class Reordered { Heat, Off, Auto };
PLC_ENUM_NAMES(Reordered, "heat", "off", "auto")

struct Unit : ControlUnit {
    using ControlUnit::ControlUnit;
    Setpoint<float> target{this, "target", 21.0f, Options{.min = 5, .max = 30, .key = "target"}};
    Setpoint<Mode> mode{this, "mode", Mode::Auto, Options{.key = "mode"}};
    Setpoint<bool> on{this, "on", false, Options{.key = "on"}};
    Setpoint<Text<16>> pw{this, "pw", "default", Options{.secret = true, .key = "pw"}};
    Variable<uint32_t> starts{this, "starts", 0, Options{.persist = true, .key = "starts"}};
    Variable<int> scratch{this, "scratch", 0};
    float atSetup = 0;
    void setup() override { atSetup = target; }
};

template <class U = Unit>
struct Rig {
    ManualPort port;
    Runtime plc{"plc", port};
    U u{plc, "u"};
    Persistence persistence;
    BindingManager io;
    Commissioning commissioning{io};
    Console console{plc, commissioning, persistence};

    explicit Rig(MemoryStore& s) : persistence(s), io(s) {
        plc.addService(persistence, {}, 500);
        plc.every(u, 500);
    }
    void start() { TEST_ASSERT_TRUE(plc.start()); }
    void cycle() {
        clk.t += 500;
        plc.task(TaskClass::Normal)->runCycle();
        persistence.poll();
    }
    std::string cmd(const char* line, Console::Action expected = Console::Action::None) {
        char buf[128];
        char reply[1024];
        std::strcpy(buf, line);
        TEST_ASSERT_TRUE(console.handle(buf, reply, sizeof reply) == expected);
        return reply;
    }
};

static void test_round_trip_of_every_kind() {
    MemoryStore s;
    {
        Rig<> r(s);
        r.start();
        r.cycle();
        TEST_ASSERT_EQUAL(WriteResult::Ok, r.u.target.submit("23.5"));
        TEST_ASSERT_EQUAL(WriteResult::Ok, r.u.mode.submit("heat"));
        TEST_ASSERT_EQUAL(WriteResult::Ok, r.u.on.submit("ON"));
        TEST_ASSERT_EQUAL(WriteResult::Ok, r.u.pw.submit("with space"));
        r.u.starts = 4000000001u;
        r.u.scratch = 5;
        r.cycle();
        r.persistence.flush();
        TEST_ASSERT_EQUAL(5, s.data.size());  // scratch is not persisted
    }
    Rig<> r(s);
    r.start();
    TEST_ASSERT_EQUAL_FLOAT(23.5f, r.u.target);
    TEST_ASSERT_TRUE(r.u.mode == Mode::Heat);
    TEST_ASSERT_TRUE(r.u.on);
    TEST_ASSERT_TRUE(r.u.pw.get() == "with space");
    TEST_ASSERT_EQUAL_UINT32(4000000001u, r.u.starts);
    TEST_ASSERT_EQUAL(0, r.persistence.loadErrors());
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(23.5f, r.u.atSetup);  // setup() already sees it
    TEST_ASSERT_EQUAL_FLOAT(23.5f, r.u.target);
}

static void test_empty_text_is_stored() {
    MemoryStore s;
    {
        Rig<> r(s);
        r.start();
        r.cycle();
        r.u.pw.submit("");
        r.cycle();
        r.persistence.flush();
    }
    Rig<> r(s);
    r.start();
    TEST_ASSERT_TRUE(r.u.pw.get().empty());
}

static void test_defaults_are_not_written() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    for (int i = 0; i < 200; ++i) r.cycle();
    TEST_ASSERT_EQUAL(0, s.saves);
}

static void test_debounce() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    r.cycle();
    for (int i = 0; i < 8; ++i) {  // dialled for 4 s
        r.u.target.submit(i % 2 ? "22" : "23");
        r.cycle();
    }
    TEST_ASSERT_EQUAL(0, s.saves);
    for (int i = 0; i < 9; ++i) r.cycle();
    TEST_ASSERT_EQUAL(0, s.saves);
    r.cycle();
    TEST_ASSERT_EQUAL(1, s.saves);
    for (int i = 0; i < 200; ++i) r.cycle();
    TEST_ASSERT_EQUAL(1, s.saves);
}

static void test_steady_changes_are_still_saved() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    for (int i = 0; i < 260; ++i) {  // 130 s, changing every cycle
        r.u.target.submit(i % 2 ? "22" : "23");
        r.cycle();
    }
    TEST_ASSERT_EQUAL(2, s.saves);
}

static void test_unchanged_result_is_not_rewritten() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    r.cycle();
    r.u.target.submit("22");
    for (int i = 0; i < 15; ++i) r.cycle();
    TEST_ASSERT_EQUAL(1, s.saves);
    r.u.target.submit("25");
    r.cycle();
    r.u.target.submit("22");
    for (int i = 0; i < 15; ++i) r.cycle();
    TEST_ASSERT_EQUAL(1, s.saves);
}

static void test_damaged_record_gives_default() {
    MemoryStore s;
    {
        Rig<> r(s);
        r.start();
        r.cycle();
        r.u.target.submit("25");
        r.cycle();
        r.persistence.flush();
    }
    const std::vector<uint8_t> good = s.data["target"];
    for (size_t i = 0; i < good.size(); ++i) {
        s.data["target"] = good;
        s.data["target"][i] ^= 0x10;
        Rig<> r(s);
        r.start();
        TEST_ASSERT_EQUAL_FLOAT(21.0f, r.u.target);
        TEST_ASSERT_EQUAL(1, r.persistence.loadErrors());
    }
    s.data["target"] = {1, 2};
    Rig<> r(s);
    r.start();
    TEST_ASSERT_EQUAL_FLOAT(21.0f, r.u.target);
}

struct NewFirmware : ControlUnit {
    using ControlUnit::ControlUnit;
    Setpoint<float> target{this, "target", 18.0f, Options{.min = 5, .max = 20, .key = "target"}};
    Setpoint<Reordered> mode{this, "mode", Reordered::Off, Options{.key = "mode"}};
    Setpoint<int> on{this, "on", 7, Options{.key = "on"}};
    float atSetup = 0;
};

static void test_new_firmware_checks_old_records() {
    MemoryStore s;
    {
        Rig<> r(s);
        r.start();
        r.cycle();
        r.u.target.submit("25");
        r.u.mode.submit("heat");
        r.u.on.submit("ON");
        r.cycle();
        r.persistence.flush();
    }
    Rig<NewFirmware> r(s);
    r.start();
    TEST_ASSERT_EQUAL_FLOAT(18.0f, r.u.target);          // 25 is outside the new range
    TEST_ASSERT_TRUE(r.u.mode == Reordered::Heat);       // by name, not by number
    TEST_ASSERT_EQUAL(7, r.u.on);                        // bool record, now an int
    TEST_ASSERT_EQUAL(2, r.persistence.loadErrors());
}

static void test_failed_save_is_retried() {
    MemoryStore s;
    s.failSave = true;
    Rig<> r(s);
    r.start();
    r.cycle();
    r.u.target.submit("25");
    for (int i = 0; i < 12; ++i) r.cycle();
    TEST_ASSERT_EQUAL(1, r.persistence.saveErrors());
    s.failSave = false;
    for (int i = 0; i < 12; ++i) r.cycle();
    TEST_ASSERT_EQUAL(1, s.saves);
}

static void test_stop_saves_pending_changes() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    r.cycle();
    r.u.target.submit("25");
    r.cycle();
    TEST_ASSERT_EQUAL(0, s.saves);
    r.plc.stop();
    TEST_ASSERT_EQUAL(1, s.saves);
}

static void test_factory_reset() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    r.cycle();
    r.u.target.submit("25");
    r.cycle();
    r.persistence.flush();
    TEST_ASSERT_EQUAL(1, s.data.size());
    r.u.target.submit("26");
    r.cycle();
    r.cmd("factory-reset", Console::Action::Restart);
    for (int i = 0; i < 20; ++i) r.cycle();
    r.plc.stop();  // must not bring anything back
    TEST_ASSERT_EQUAL(0, s.data.size());
}

struct Huge {
    char bytes[300];
};
struct HugeUnit : ControlUnit {
    using ControlUnit::ControlUnit;
    Variable<Huge> huge{this, "huge", Huge{}, Options{.persist = true}};
};

static void test_too_large_type_fails_at_start() {
    MemoryStore s;
    Rig<HugeUnit> r(s);
    TEST_ASSERT_FALSE(r.plc.start());
}

static void test_console() {
    MemoryStore s;
    Rig<> r(s);
    r.start();
    r.cycle();
    TEST_ASSERT_EQUAL_STRING("plc/u/target = 21 (good)", r.cmd("get plc/u/target").c_str());
    TEST_ASSERT_EQUAL_STRING("ok", r.cmd("set plc/u/target 24.5").c_str());
    TEST_ASSERT_EQUAL_STRING("ok", r.cmd("set plc/u/pw two words").c_str());
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(24.5f, r.u.target);
    TEST_ASSERT_TRUE(r.u.pw.get() == "two words");
    TEST_ASSERT_EQUAL_STRING("plc/u/pw = **** (good)", r.cmd("get plc/u/pw").c_str());
    TEST_ASSERT_EQUAL_STRING_LEN("error: ", r.cmd("set plc/u/target 99").c_str(), 7);
    TEST_ASSERT_EQUAL_STRING_LEN("error: ", r.cmd("set plc/u/starts 1").c_str(), 7);
    TEST_ASSERT_EQUAL_STRING("error: unknown path", r.cmd("set plc/nope 1").c_str());
    TEST_ASSERT_EQUAL_STRING("error: unknown path", r.cmd("get").c_str());
    TEST_ASSERT_EQUAL_STRING_LEN("commands:", r.cmd("help").c_str(), 9);
    r.cmd("commission on");
    TEST_ASSERT_TRUE(r.commissioning.active());
    r.cmd("commission off");
    TEST_ASSERT_FALSE(r.commissioning.active());
    r.cmd("restart", Console::Action::Restart);
}

void setUp() { setClock(&clk); }
void tearDown() {}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_round_trip_of_every_kind);
    RUN_TEST(test_empty_text_is_stored);
    RUN_TEST(test_defaults_are_not_written);
    RUN_TEST(test_debounce);
    RUN_TEST(test_steady_changes_are_still_saved);
    RUN_TEST(test_unchanged_result_is_not_rewritten);
    RUN_TEST(test_damaged_record_gives_default);
    RUN_TEST(test_new_firmware_checks_old_records);
    RUN_TEST(test_failed_save_is_retried);
    RUN_TEST(test_stop_saves_pending_changes);
    RUN_TEST(test_factory_reset);
    RUN_TEST(test_too_large_type_fails_at_start);
    RUN_TEST(test_console);
    return UNITY_END();
}
