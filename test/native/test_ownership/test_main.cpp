// Working vs committed copies: what the owning task, other tasks and remote writers see.
#include <plc_core.h>
#include <unity.h>

#include <thread>

using namespace mplc;

enum class Mode { Off, Auto };
PLC_ENUM_NAMES(Mode, "off", "auto")

static constexpr uint8_t kOwner = 1;
static constexpr uint8_t kOther = 2;

struct InTask {  // runs a block as if inside control task `id`
    explicit InTask(uint8_t id) : prev(osal::currentTaskId()) { osal::setCurrentTaskId(id); }
    ~InTask() { osal::setCurrentTaskId(prev); }
    uint8_t prev;
};

void setUp() {}
void tearDown() { osal::setCurrentTaskId(0); }

static void test_writes_visible_to_others_only_after_commit() {
    Node root{"plc"};
    Output<bool> relay{&root, "relay", false};
    Variable<float> demand{&root, "demand", 0.0f};
    relay.bindOwner(kOwner);
    demand.bindOwner(kOwner);

    {
        InTask t(kOwner);
        relay = true;
        demand = 1.5f;
        TEST_ASSERT_TRUE(relay.get());         // the owner sees its own writes at once
        TEST_ASSERT_EQUAL_FLOAT(1.5f, demand.get());
    }
    TEST_ASSERT_FALSE(relay.get());             // others still see the committed value
    TEST_ASSERT_EQUAL_UINT32(0, relay.version());
    {
        InTask t(kOther);
        TEST_ASSERT_EQUAL_FLOAT(0.0f, demand.get());
    }

    {
        InTask t(kOwner);
        relay.commit();
        demand.commit();
    }
    TEST_ASSERT_TRUE(relay.get());
    TEST_ASSERT_EQUAL_FLOAT(1.5f, demand.get());
    TEST_ASSERT_EQUAL_UINT32(1, relay.version());
}

static void test_commit_without_writes_changes_nothing() {
    Node root{"plc"};
    Variable<int> v{&root, "v", 3};
    v.bindOwner(kOwner);
    InTask t(kOwner);
    v.commit();
    v = 3;  // same value
    v.commit();
    TEST_ASSERT_EQUAL_UINT32(0, v.version());
}

static void test_foreign_writes_are_deferred_to_the_owner() {
    Node root{"plc"};
    Variable<int> shared{&root, "shared", 0};
    Sensor<float> temp{&root, "temp"};
    shared.bindOwner(kOwner);
    temp.bindOwner(kOwner);

    {
        InTask t(kOther);  // another unit and a driver write
        shared = 7;
        DriverAccess::write(temp, 20.5f);
        TEST_ASSERT_EQUAL_INT(0, shared.get());
    }
    TEST_ASSERT_TRUE(shared.hasPending());
    TEST_ASSERT_FALSE(shared.applyPending());  // only the owner may apply

    InTask t(kOwner);
    TEST_ASSERT_TRUE(shared.applyPending());   // copy-in at cycle start also commits
    TEST_ASSERT_TRUE(temp.applyPending());
    TEST_ASSERT_EQUAL_INT(7, shared.get());
    TEST_ASSERT_TRUE(temp.quality() == Quality::Good);
    osal::setCurrentTaskId(0);
    TEST_ASSERT_EQUAL_INT(7, shared.get());
    TEST_ASSERT_EQUAL_FLOAT(20.5f, temp.get());
    TEST_ASSERT_EQUAL_UINT32(1, temp.version());
}

static void test_outputs_refuse_foreign_writes() {
    Node root{"plc"};
    Output<bool> relay{&root, "relay", false};
    Status<Mode> st{&root, "st", Mode::Off};
    relay.bindOwner(kOwner);
    st.bindOwner(kOwner);
    {
        InTask t(kOther);
        relay = true;
        st = Mode::Auto;
    }
    relay = true;  // not a control task at all
    TEST_ASSERT_FALSE(relay.hasPending());
    TEST_ASSERT_FALSE(relay.get());
    TEST_ASSERT_EQUAL_UINT32(2, relay.ownerViolations());
    TEST_ASSERT_EQUAL_UINT32(1, st.ownerViolations());
}

static void test_remote_write_reaches_owner_at_copy_in() {
    Node root{"plc"};
    Setpoint<float> target{&root, "target", 21.0f, Options{.min = 5, .max = 30}};
    target.bindOwner(kOwner);
    TEST_ASSERT_TRUE(target.submit("23") == WriteResult::Ok);
    {
        InTask t(kOwner);
        TEST_ASSERT_EQUAL_FLOAT(21.0f, target.get());  // mid-cycle: unchanged
        target.applyPending();
        TEST_ASSERT_EQUAL_FLOAT(23.0f, target.get());
    }
    TEST_ASSERT_EQUAL_FLOAT(23.0f, target.get());
}

static void test_bind_owner_keeps_value_set_before_start() {
    Node root{"plc"};
    Setpoint<int> sp{&root, "sp", 1};
    sp = 5;  // e.g. loaded from NVS before start
    sp.bindOwner(kOwner);
    InTask t(kOwner);
    TEST_ASSERT_EQUAL_INT(5, sp.get());
}

static void test_latch_safe_wins_over_everything() {
    Node root{"plc"};
    Output<bool> relay{&root, "relay", false};
    relay.bindOwner(kOwner);
    {
        InTask t(kOwner);
        relay = true;
        relay.commit();
    }
    TEST_ASSERT_TRUE(relay.get());

    {
        InTask t(kOwner);
        relay = true;  // write in flight while the runtime latches
        relay.latchSafe();
        TEST_ASSERT_FALSE(relay.get());
        relay = true;
        relay.commit();
    }
    TEST_ASSERT_FALSE(relay.get());
    TEST_ASSERT_TRUE(relay.latched());
}

static void test_owner_reads_are_stable_while_others_write() {
    Node root{"plc"};
    Variable<int> v{&root, "v", 0};
    v.bindOwner(kOwner);
    std::thread other([&] {
        InTask t(kOther);
        for (int i = 1; i <= 10000; ++i) v = i;
    });
    InTask t(kOwner);
    bool stable = true;
    for (int i = 0; i < 10000; ++i) {
        if (v.get() != 0) stable = false;  // nothing applied without copy-in
    }
    other.join();
    TEST_ASSERT_TRUE(stable);
    v.applyPending();
    TEST_ASSERT_EQUAL_INT(10000, v.get());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_writes_visible_to_others_only_after_commit);
    RUN_TEST(test_commit_without_writes_changes_nothing);
    RUN_TEST(test_foreign_writes_are_deferred_to_the_owner);
    RUN_TEST(test_outputs_refuse_foreign_writes);
    RUN_TEST(test_remote_write_reaches_owner_at_copy_in);
    RUN_TEST(test_bind_owner_keeps_value_set_before_start);
    RUN_TEST(test_latch_safe_wins_over_everything);
    RUN_TEST(test_owner_reads_are_stable_while_others_write);
    return UNITY_END();
}
