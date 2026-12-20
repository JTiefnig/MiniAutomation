// MQTT bridge rules against a fake broker connection and clock.
#include <plc_core.h>
#include <unity.h>

#include <cstring>
#include <string>
#include <vector>

#include "../../../examples/heating/heating_controller.h"

using namespace mplc;

struct FakeClock : Clock {
    Millis t = 100000;
    Millis nowMs() const override { return t; }
};
static FakeClock clk;

struct ManualPort : TaskPort {
    bool startTask(const TaskSpec&, void (*)(void*), void*) override { return true; }
    void sleepUntil(Millis) override {}
};

struct FakeBroker : MqttTransport {
    struct Msg {
        std::string topic, payload;
        bool retain;
    };
    std::vector<Msg> msgs;
    std::vector<std::string> subs;
    bool accept = true;
    bool publish(const char* t, const char* p, uint8_t, bool r) override {
        if (accept) msgs.push_back({t, p, r});
        return accept;
    }
    bool subscribe(const char* t, uint8_t) override {
        subs.push_back(t);
        return true;
    }
    const Msg* last(const std::string& topic) const {
        for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
            if (it->topic == topic) return &*it;
        }
        return nullptr;
    }
    size_t count(const std::string& topic) const {
        size_t n = 0;
        for (auto& m : msgs) n += m.topic == topic;
        return n;
    }
    bool subscribed(const std::string& t) const {
        for (auto& s : subs) {
            if (s == t) return true;
        }
        return false;
    }
};

struct Echo : MqttCommandHandler {
    void onCommand(const char* name, const char* payload, char* reply, size_t len) override {
        std::snprintf(reply, len, "%s:%s", name, payload);
    }
};

struct Rig {
    ManualPort port;
    Runtime plc{"plc", port};
    HeatingController heating{plc, "heating"};
    Component sys{plc, "sys"};
    Setpoint<int> fast{&sys, "fast", 0, Options{.mqtt = true, .minIntervalMs = 0}};
    Setpoint<int> beat{&sys, "beat", 0, Options{.mqtt = true, .heartbeatMs = 5000}};
    Setpoint<Text<16>> secret{&sys, "secret", "hunter2", Options{.mqtt = true, .secret = true}};
    Variable<int> internal{&sys, "internal", 1};
    FakeBroker broker;
    Echo echo;
    MqttBridgeConfig cfg;
    MqttBridge bridge;

    static MqttBridgeConfig config() {
        MqttBridgeConfig c;
        c.deviceId = "dev1";
        c.deviceName = "Boiler room";
        c.swVersion = "1.0";
        return c;
    }
    Rig() : cfg(config()), bridge(plc, broker, cfg) {
        plc.every(heating, 500);
        TEST_ASSERT_TRUE(plc.start());
        bridge.setCommandHandler("sys/commission", echo);
        TEST_ASSERT_TRUE(bridge.begin());
    }
    void connect() {
        bridge.onConnected();
        for (int i = 0; i < 5; ++i) {
            bridge.poll();
            clk.t += 2000;
        }
    }
    void in(const char* topic, const char* payload, bool retained = false) {
        bridge.onMessage(topic, std::strlen(topic), payload, std::strlen(payload), retained);
    }
    void cycle() {
        plc.task(TaskClass::Normal)->runCycle();
        plc.housekeeping();
    }
};

void setUp() { setClock(&clk); }
void tearDown() { setClock(nullptr); }

static void test_connect_publishes_retained_state_once() {
    Rig r;
    r.bridge.poll();
    TEST_ASSERT_EQUAL_UINT(0, r.broker.msgs.size());  // offline: silent
    r.connect();
    TEST_ASSERT_EQUAL_STRING("plc/status", r.broker.msgs[0].topic.c_str());
    TEST_ASSERT_EQUAL_STRING("online", r.broker.msgs[0].payload.c_str());
    TEST_ASSERT_EQUAL_STRING("21", r.broker.last("plc/heating/target")->payload.c_str());
    TEST_ASSERT_TRUE(r.broker.last("plc/heating/target")->retain);
    TEST_ASSERT_EQUAL_UINT(1, r.broker.count("plc/heating/target"));
    TEST_ASSERT_TRUE(r.broker.subscribed("plc/heating/target/set"));
    TEST_ASSERT_FALSE(r.broker.subscribed("plc/heating/heating/set"));
    TEST_ASSERT_NULL(r.broker.last("plc/sys/internal"));

    r.connect();  // reconnect republishes
    TEST_ASSERT_EQUAL_UINT(2, r.broker.count("plc/heating/target"));
}

static void test_secret_is_never_published_but_writable() {
    Rig r;
    r.connect();
    for (auto& m : r.broker.msgs) TEST_ASSERT_NULL(std::strstr(m.payload.c_str(), "hunter2"));
    TEST_ASSERT_NULL(r.broker.last("plc/sys/secret"));
    r.in("plc/sys/secret/set", "new");
    r.cycle();
    TEST_ASSERT_TRUE(r.secret.get() == "new");
}

static void test_commands() {
    Rig r;
    r.connect();
    r.in("plc/heating/target/set", "23.5");
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(23.5f, r.heating.target.get());
    r.bridge.poll();
    TEST_ASSERT_EQUAL_STRING("23.5", r.broker.last("plc/heating/target")->payload.c_str());

    r.in("plc/heating/target/set", "10", /*retained*/ true);
    r.cycle();
    TEST_ASSERT_EQUAL_FLOAT(23.5f, r.heating.target.get());

    TEST_ASSERT_EQUAL_UINT32(0, r.bridge.rejected());
    r.in("plc/heating/target/set", "99");
    r.in("plc/heating/heating/set", "ON");  // output: not writable
    r.in("plc/sys/internal/set", "5");      // not exposed
    r.in("plc/nope/set", "1");
    r.in("set", "1");
    r.in("plc/heating/target", "10");
    TEST_ASSERT_EQUAL_UINT32(6, r.bridge.rejected());
}

static void test_inbound_rate_limit() {
    Rig r;
    r.connect();
    for (int i = 0; i < 15; ++i) r.in("plc/sys/fast/set", std::to_string(i).c_str());
    TEST_ASSERT_EQUAL_UINT32(5, r.bridge.rejected());
    clk.t += 1000;
    r.in("plc/sys/fast/set", "77");
    r.cycle();
    TEST_ASSERT_EQUAL_INT(77, r.fast.get());
}

static void test_throttle_latest_value_wins_and_heartbeat() {
    Rig r;
    r.connect();
    r.bridge.poll();
    const size_t n = r.broker.count("plc/sys/beat");
    r.beat = 1;
    clk.t += 1000;
    r.bridge.poll();
    r.beat = 2;
    r.beat = 3;
    clk.t += 500;
    r.bridge.poll();  // inside minInterval
    TEST_ASSERT_EQUAL_UINT(n + 1, r.broker.count("plc/sys/beat"));
    clk.t += 500;
    r.bridge.poll();
    TEST_ASSERT_EQUAL_UINT(n + 2, r.broker.count("plc/sys/beat"));
    TEST_ASSERT_EQUAL_STRING("3", r.broker.last("plc/sys/beat")->payload.c_str());
    clk.t += 5000;
    r.bridge.poll();
    TEST_ASSERT_EQUAL_UINT(n + 3, r.broker.count("plc/sys/beat"));
}

static void test_token_bucket_bounds_output() {
    Rig r;
    r.connect();
    r.broker.msgs.clear();
    for (int i = 0; i < 500; ++i) {  // 5 s, a change every 10 ms
        r.fast = i;
        clk.t += 10;
        r.bridge.poll();
    }
    TEST_ASSERT_TRUE(r.broker.count("plc/sys/fast") <= 150);  // 50 burst + 20/s * 5 s
    TEST_ASSERT_TRUE(r.broker.count("plc/sys/fast") >= 100);
    clk.t += 1000;
    r.bridge.poll();
    TEST_ASSERT_EQUAL_STRING("499", r.broker.last("plc/sys/fast")->payload.c_str());
}

static void test_refused_publish_is_retried() {
    Rig r;
    r.connect();
    r.fast = 9;
    r.broker.accept = false;
    r.bridge.poll();
    r.broker.accept = true;
    r.bridge.poll();
    TEST_ASSERT_EQUAL_STRING("9", r.broker.last("plc/sys/fast")->payload.c_str());
}

static void test_sensor_quality_topic() {
    Rig r;
    r.connect();
    TEST_ASSERT_EQUAL_STRING("unconfigured", r.broker.last("plc/heating/temperature/quality")->payload.c_str());
    TEST_ASSERT_NULL(r.broker.last("plc/heating/temperature"));
    DriverAccess::write(r.heating.temperature, 20.5f);
    r.cycle();
    r.bridge.poll();
    TEST_ASSERT_EQUAL_STRING("good", r.broker.last("plc/heating/temperature/quality")->payload.c_str());
    TEST_ASSERT_EQUAL_STRING("20.5", r.broker.last("plc/heating/temperature")->payload.c_str());
}

static void test_discovery() {
    Rig r;
    r.connect();
    const auto* number = r.broker.last("homeassistant/number/dev1/heating_target/config");
    TEST_ASSERT_NOT_NULL(number);
    TEST_ASSERT_TRUE(number->retain);
    TEST_ASSERT_EQUAL_STRING(
        "{\"name\":\"heating target\",\"unique_id\":\"dev1_heating_target\",\"state_topic\":\"plc/heating/target\","
        "\"command_topic\":\"plc/heating/target/set\",\"unit_of_measurement\":\"°C\",\"device_class\":\"temperature\","
        "\"min\":5,\"max\":30,\"step\":0.5,\"mode\":\"box\",\"availability\":[{\"topic\":\"plc/status\"}],"
        "\"availability_mode\":\"all\",\"device\":{\"identifiers\":[\"dev1\"],\"name\":\"Boiler room\","
        "\"manufacturer\":\"MiniAutomation\",\"sw_version\":\"1.0\"}}",
        number->payload.c_str());
    const auto* select = r.broker.last("homeassistant/select/dev1/heating_mode/config");
    TEST_ASSERT_NOT_NULL(select);
    TEST_ASSERT_NOT_NULL(std::strstr(select->payload.c_str(), "\"options\":[\"off\",\"auto\",\"heat\"]"));
    TEST_ASSERT_NOT_NULL(r.broker.last("homeassistant/binary_sensor/dev1/heating_heating/config"));
    const auto* temp = r.broker.last("homeassistant/sensor/dev1/heating_temperature/config");
    TEST_ASSERT_NOT_NULL(std::strstr(temp->payload.c_str(), "plc/heating/temperature/quality"));
    TEST_ASSERT_NULL(r.broker.last("homeassistant/number/dev1/heating_hysteresis/config"));  // mqtt only

    const size_t n = r.broker.count("homeassistant/number/dev1/heating_target/config");
    r.in("homeassistant/status", "online");
    r.bridge.poll();
    r.bridge.poll();
    TEST_ASSERT_EQUAL_UINT(n + 1, r.broker.count("homeassistant/number/dev1/heating_target/config"));
}

static void test_command_handler() {
    Rig r;
    r.connect();
    TEST_ASSERT_TRUE(r.broker.subscribed("plc/sys/commission/+/set"));
    r.in("plc/sys/commission/scan/set", "onewire");
    r.in("plc/sys/commission/scan/set", "second");  // one at a time
    TEST_ASSERT_EQUAL_UINT32(1, r.bridge.rejected());
    r.bridge.poll();
    TEST_ASSERT_EQUAL_STRING("scan:onewire", r.broker.last("plc/sys/commission/result")->payload.c_str());
    TEST_ASSERT_FALSE(r.broker.last("plc/sys/commission/result")->retain);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_connect_publishes_retained_state_once);
    RUN_TEST(test_secret_is_never_published_but_writable);
    RUN_TEST(test_commands);
    RUN_TEST(test_inbound_rate_limit);
    RUN_TEST(test_throttle_latest_value_wins_and_heartbeat);
    RUN_TEST(test_token_bucket_bounds_output);
    RUN_TEST(test_refused_publish_is_retried);
    RUN_TEST(test_sensor_quality_topic);
    RUN_TEST(test_discovery);
    RUN_TEST(test_command_handler);
    return UNITY_END();
}
