// Binding layer and commissioning with a fake driver and an in-memory store.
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
    bool failSave = false;
    size_t load(const char* key, void* buf, size_t len) override {
        auto it = data.find(key);
        if (it == data.end() || it->second.size() > len) return 0;
        std::memcpy(buf, it->second.data(), it->second.size());
        return it->second.size();
    }
    bool save(const char* key, const void* d, size_t len) override {
        if (failSave) return false;
        const uint8_t* p = static_cast<const uint8_t*>(d);
        data[key].assign(p, p + len);
        return true;
    }
    bool clear() override {
        data.clear();
        return true;
    }
};

struct FakeRelays : Driver {
    std::map<uint64_t, float> out;
    int writes = 0;
    const char* id() const override { return "relays"; }
    bool supports(Role r, ValueKind k) const override { return r == Role::Output && k == ValueKind::Bool; }
    size_t scan(FoundDevice* o, size_t max) override {
        for (size_t i = 0; i < 4 && i < max; ++i) o[i] = {i, 0, false};
        return 4;
    }
    BindError attach(uint64_t a, Role) override { return a < 4 ? BindError::Ok : BindError::BadAddress; }
    bool write(uint64_t a, float v) override {
        out[a] = v;
        ++writes;
        return true;
    }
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
        auto it = temps.find(a);
        q = it == temps.end() ? Quality::Invalid : Quality::Good;
        if (it != temps.end()) v = it->second;
        return true;
    }
};

struct Unit : ControlUnit {
    using ControlUnit::ControlUnit;
    Sensor<float> temp{this, "temp"};
    Output<bool> relay{this, "relay", false};
    Output<bool> inverse{this, "inverse", true};  // safe value is ON
    bool want = false;
    void execute() override { relay = want; }
};

struct Rig {
    ManualPort port;
    Runtime plc{"plc", port};
    Unit u{plc, "u"};
    FakeRelays relays;
    FakeTemps temps;
    BindingManager io;
    explicit Rig(MemoryStore& s, bool defaults = true) : io(s) {
        temps.temps = {{0x28AA, 21.5f}, {0x28BB, 30.0f}};
        io.addDriver(relays);
        io.addDriver(temps);
        if (defaults) {
            io.addDefault(u.temp, "temps", BindingManager::kFirstFound);
            io.addDefault(u.relay, "relays", 1);
            io.addDefault(u.inverse, "relays", 2);
        }
        plc.addService(io, {"io", 2, 4096, 1}, 20);
        plc.every(u, 100);
    }
    void cycle() { clk.t = plc.task(TaskClass::Normal)->runCycle(); }
};

void setUp() { setClock(&clk); }
void tearDown() { setClock(nullptr); }

static void test_defaults_and_safe_values_before_first_scan() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    TEST_ASSERT_EQUAL_FLOAT(0, r.relays.out.at(1));
    TEST_ASSERT_EQUAL_FLOAT(1, r.relays.out.at(2));
    TEST_ASSERT_EQUAL_UINT(0, s.data.size());  // defaults are not written to flash

    r.io.poll();
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(21.5f, r.u.temp.get());
    TEST_ASSERT_TRUE(r.u.temp.quality() == Quality::Good);
}

static void test_outputs_written_on_change_only() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    const int before = r.relays.writes;
    r.cycle();
    r.io.poll();
    r.io.poll();
    TEST_ASSERT_EQUAL_INT(before, r.relays.writes);
    r.u.want = true;
    r.cycle();
    r.io.poll();
    r.io.poll();
    TEST_ASSERT_EQUAL_INT(before + 1, r.relays.writes);
    TEST_ASSERT_EQUAL_FLOAT(1, r.relays.out.at(1));
    r.plc.stop();
    r.io.applyOutputs();
    TEST_ASSERT_EQUAL_FLOAT(0, r.relays.out.at(1));
}

static void test_missing_sensor_is_invalid_and_keeps_last_value() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    r.io.poll();
    r.cycle();
    r.temps.temps.clear();
    r.io.poll();
    r.cycle();
    TEST_ASSERT_TRUE(r.u.temp.quality() == Quality::Invalid);
    TEST_ASSERT_EQUAL_FLOAT(21.5f, r.u.temp.get());
}

static void test_rebind_drives_old_address_safe() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    r.u.want = true;
    r.cycle();
    r.io.poll();
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "relays", 3, "pump") == BindError::Ok);
    TEST_ASSERT_EQUAL_FLOAT(0, r.relays.out.at(1));  // left safe
    TEST_ASSERT_EQUAL_FLOAT(1, r.relays.out.at(3));  // takes over at once
    TEST_ASSERT_TRUE(r.io.unbind("plc/u/relay") == BindError::Ok);
    TEST_ASSERT_EQUAL_FLOAT(0, r.relays.out.at(3));
}

static void test_bind_errors_keep_the_old_binding() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    TEST_ASSERT_TRUE(r.io.bind("plc/nope", "relays", 1, "") == BindError::UnknownChannel);
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "nope", 1, "") == BindError::UnknownDriver);
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "temps", 1, "") == BindError::WrongType);
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "relays", 2, "") == BindError::AddressInUse);
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "relays", 9, "") == BindError::BadAddress);
    r.u.want = true;
    r.cycle();
    r.io.poll();
    TEST_ASSERT_EQUAL_FLOAT(1, r.relays.out.at(1));
    s.failSave = true;
    TEST_ASSERT_TRUE(r.io.bind("plc/u/relay", "relays", 3, "") == BindError::StoreFailed);
}

static void test_table_survives_restart_and_damage_falls_back() {
    MemoryStore s;
    {
        Rig r(s);
        TEST_ASSERT_TRUE(r.plc.start());
        TEST_ASSERT_TRUE(r.io.bind("plc/u/temp", "temps", 0x28BB, "flow pipe") == BindError::Ok);
        TEST_ASSERT_TRUE(r.io.unbind("plc/u/relay") == BindError::Ok);
    }
    {
        Rig r(s);
        TEST_ASSERT_TRUE(r.plc.start());
        r.io.poll();
        r.cycle();
        TEST_ASSERT_EQUAL_FLOAT(30.0f, r.u.temp.get());
        for (size_t i = 0; i < r.io.channelCount(); ++i) {
            const auto c = r.io.channel(i);
            if (!std::strcmp(c.path, "plc/u/temp")) TEST_ASSERT_EQUAL_STRING("flow pipe", c.label.c_str());
            if (!std::strcmp(c.path, "plc/u/relay")) TEST_ASSERT_NULL(c.driver);  // default not reapplied
        }
    }
    s.data["#bindings"][10] ^= 1;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    r.io.poll();
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(21.5f, r.u.temp.get());
}

static void test_pin_guard() {
    PinGuard g;
    TEST_ASSERT_TRUE(g.reserve(21));
    TEST_ASSERT_FALSE(g.reserve(21));
    TEST_ASSERT_TRUE(g.check(21, false) == BindError::PinReserved);
    TEST_ASSERT_TRUE(g.check(7, false) == BindError::PinUnsafe);
    TEST_ASSERT_TRUE(g.check(34, true) == BindError::PinUnsafe);
    TEST_ASSERT_TRUE(g.check(34, false) == BindError::Ok);
    TEST_ASSERT_TRUE(g.check(12, true) == BindError::PinUnsafe);
    g.allowStrapping(12);
    TEST_ASSERT_TRUE(g.check(12, true) == BindError::Ok);
    TEST_ASSERT_TRUE(g.check(40, false) == BindError::BadAddress);
    TEST_ASSERT_TRUE(g.check(1ull << 33, false) == BindError::BadAddress);
    TEST_ASSERT_TRUE(g.claim(25, true) == BindError::Ok);
    TEST_ASSERT_TRUE(g.claim(25, true) == BindError::PinReserved);
    g.release(25);
    TEST_ASSERT_TRUE(g.claim(25, true) == BindError::Ok);
}

static void test_commissioning() {
    MemoryStore s;
    Rig r(s);
    TEST_ASSERT_TRUE(r.plc.start());
    Commissioning com(r.io);
    char reply[1024];

    com.handle("bind", "plc/u/relay relays 3", reply, sizeof reply);
    TEST_ASSERT_NOT_NULL(std::strstr(reply, "commissioning is off"));
    TEST_ASSERT_EQUAL_UINT(0, s.data.size());

    com.enable(5000);
    com.handle("bind", "plc/u/relay relays 3 boiler \"pump\"", reply, sizeof reply);
    TEST_ASSERT_EQUAL_STRING("{\"command\":\"bind\",\"ok\":true}", reply);
    com.handle("scan", "temps", reply, sizeof reply);
    TEST_ASSERT_EQUAL_STRING(
        "{\"command\":\"scan\",\"ok\":true,\"driver\":\"temps\",\"devices\":["
        "{\"address\":\"10410\",\"reading\":21.5,\"channel\":\"plc/u/temp\"},"
        "{\"address\":\"10427\",\"reading\":30}]}",
        reply);
    com.handle("list", "", reply, sizeof reply);
    TEST_ASSERT_NOT_NULL(std::strstr(reply, "boiler \\\"pump\\\""));
    char tiny[220];
    com.handle("list", "", tiny, sizeof tiny);
    TEST_ASSERT_NOT_NULL(std::strstr(tiny, "\"next\":1"));
    com.handle("bind", "plc/u/relay", reply, sizeof reply);
    TEST_ASSERT_NOT_NULL(std::strstr(reply, "usage"));
    com.handle("format", "", reply, sizeof reply);
    TEST_ASSERT_NOT_NULL(std::strstr(reply, "unknown command"));

    clk.t += 5000;
    TEST_ASSERT_FALSE(com.active());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_defaults_and_safe_values_before_first_scan);
    RUN_TEST(test_outputs_written_on_change_only);
    RUN_TEST(test_missing_sensor_is_invalid_and_keeps_last_value);
    RUN_TEST(test_rebind_drives_old_address_safe);
    RUN_TEST(test_bind_errors_keep_the_old_binding);
    RUN_TEST(test_table_survives_restart_and_damage_falls_back);
    RUN_TEST(test_pin_guard);
    RUN_TEST(test_commissioning);
    return UNITY_END();
}
