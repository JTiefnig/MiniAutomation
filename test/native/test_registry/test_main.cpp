#include <plc_core.h>
#include <unity.h>

#include <cstring>

using namespace mplc;

void setUp() {}
void tearDown() {}

static void test_find_by_path() {
    Node root{"plc"};
    Component heating{root, "heating"};
    Setpoint<float> target{&heating, "target", 21.0f};
    Variable<int> counter{&root, "counter"};
    Component empty{root, "empty"};

    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));
    TEST_ASSERT_TRUE(reg.frozen());
    TEST_ASSERT_EQUAL_UINT(2, reg.size());
    TEST_ASSERT_EQUAL_STRING("plc/counter", reg.pathAt(0));  // sorted
    TEST_ASSERT_EQUAL_STRING("plc/heating/target", reg.pathAt(1));
    TEST_ASSERT_EQUAL_PTR(&target, reg.find("plc/heating/target"));
    TEST_ASSERT_EQUAL_PTR(&counter, reg.find("plc/counter"));
    TEST_ASSERT_NULL(reg.find("plc/heating"));
    TEST_ASSERT_NULL(reg.find("plc/heating/target/set"));
    TEST_ASSERT_NULL(reg.find(nullptr));

    FreezeError err;
    TEST_ASSERT_FALSE(reg.freeze(root, &err));
    TEST_ASSERT_TRUE(err.code == FreezeError::Code::AlreadyFrozen);
    TEST_ASSERT_EQUAL_UINT(2, reg.size());  // still usable
}

static void expectError(Node& root, FreezeError::Code code, const Node* node) {
    Registry reg;
    FreezeError err;
    TEST_ASSERT_FALSE(reg.freeze(root, &err));
    TEST_ASSERT_EQUAL_STRING(toString(code), toString(err.code));
    TEST_ASSERT_EQUAL_PTR(node, err.node);
    TEST_ASSERT_EQUAL_UINT(0, reg.size());
}

static void test_rejects_bad_names() {
    for (const char* bad : {"", "a/b", "a b", "temp+", "#"}) {
        Node root{"plc"};
        Variable<int> v{&root, bad};
        expectError(root, FreezeError::Code::BadName, &v);
    }
}

static void test_rejects_duplicate_siblings() {
    Node root{"plc"};
    Component a{root, "x"};
    Variable<int> v{&a, "same"};
    Component b{root, "x"};
    expectError(root, FreezeError::Code::DuplicateName, &b);
}

static void test_entities_are_leaves() {
    Node root{"plc"};
    Variable<int> v{&root, "v"};
    Variable<int> child{&v, "child"};
    expectError(root, FreezeError::Code::EntityHasChildren, &v);
}

static void test_role_defaults() {
    Node root{"plc"};
    Sensor<float> s{&root, "s"};
    Setpoint<float> sp{&root, "sp", 1.0f};
    Output<bool> o{&root, "o", false};
    Variable<int> v{&root, "v"};
    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));
    // Nothing is exposed by default; only Setpoints persist.
    for (EntityBase* e : {static_cast<EntityBase*>(&s), static_cast<EntityBase*>(&sp),
                          static_cast<EntityBase*>(&o), static_cast<EntityBase*>(&v)}) {
        TEST_ASSERT_FALSE(e->mqtt());
        TEST_ASSERT_FALSE(e->ha());
        TEST_ASSERT_FALSE(e->ui());
    }
    TEST_ASSERT_TRUE(sp.persist());
    TEST_ASSERT_FALSE(s.persist());
    TEST_ASSERT_FALSE(v.persist());
    TEST_ASSERT_EQUAL_UINT(8, std::strlen(sp.persistKey()));
    TEST_ASSERT_EQUAL_STRING("", s.persistKey());
}

static void test_node_exposure_and_overrides() {
    Node root{"plc"};
    Component ctrl{root, "ctrl"};
    ctrl.expose(Exposure{.mqtt = true, .ha = true});
    Sensor<float> s{&ctrl, "s"};
    Setpoint<float> quiet{&ctrl, "quiet", 1.0f, Options{.ha = false, .persist = false}};
    Variable<float> internal{&ctrl, "internal", 0.0f};
    Variable<float> shown{&ctrl, "shown", 0.0f, Options{.mqtt = true}};
    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));

    TEST_ASSERT_TRUE(s.ha());
    TEST_ASSERT_TRUE(s.mqtt());
    TEST_ASSERT_FALSE(quiet.ha());     // own option wins over the node default
    TEST_ASSERT_TRUE(quiet.mqtt());    // still inherited
    TEST_ASSERT_FALSE(quiet.persist());
    TEST_ASSERT_FALSE(internal.mqtt());  // Variables never inherit exposure
    TEST_ASSERT_TRUE(shown.mqtt());
    TEST_ASSERT_FALSE(shown.ha());
}

static void test_ha_implies_mqtt() {
    Node root{"plc"};
    Sensor<float> s{&root, "s", Options{.mqtt = false, .ha = true}};
    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));
    TEST_ASSERT_TRUE(s.mqtt());
}

static void test_persist_rules() {
    {
        Node root{"plc"};
        Sensor<float> s{&root, "s", Options{.persist = true}};
        expectError(root, FreezeError::Code::PersistNotAllowed, &s);
    }
    {
        Node root{"plc"};
        Setpoint<Text<32>> pw{&root, "pw", "", Options{.ha = true, .secret = true}};
        expectError(root, FreezeError::Code::SecretExposed, &pw);
    }
    {
        Node root{"plc"};
        Setpoint<int> a{&root, "a", 0, Options{.key = "this_key_is_too_long"}};
        expectError(root, FreezeError::Code::BadKey, &a);
    }
    {
        Node root{"plc"};
        Setpoint<int> a{&root, "a", 0, Options{.key = "k1"}};
        Setpoint<int> b{&root, "b", 0, Options{.key = "k1"}};
        expectError(root, FreezeError::Code::DuplicateKey, &b);
    }
    {
        Node root{"plc"};
        Setpoint<int> a{&root, "a", 0, Options{.key = "wifi_ssid"}};
        Variable<int> b{&root, "b", 0, Options{.persist = true}};
        Registry reg;
        TEST_ASSERT_TRUE(reg.freeze(root));
        TEST_ASSERT_EQUAL_STRING("wifi_ssid", a.persistKey());
        TEST_ASSERT_TRUE(b.persist());
    }
}

static void test_hash_key_is_stable_per_path() {
    char first[16];
    {
        Node root{"plc"};
        Component g{root, "heating"};
        Setpoint<float> sp{&g, "target", 21.0f};
        Registry reg;
        TEST_ASSERT_TRUE(reg.freeze(root));
        std::strcpy(first, sp.persistKey());
    }
    Node root{"plc"};
    Component g{root, "heating"};
    Setpoint<float> sp{&g, "target", 5.0f};
    Setpoint<float> other{&g, "other", 5.0f};
    Registry reg;
    TEST_ASSERT_TRUE(reg.freeze(root));
    TEST_ASSERT_EQUAL_STRING(first, sp.persistKey());
    TEST_ASSERT_TRUE(std::strcmp(sp.persistKey(), other.persistKey()) != 0);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_find_by_path);
    RUN_TEST(test_rejects_bad_names);
    RUN_TEST(test_rejects_duplicate_siblings);
    RUN_TEST(test_entities_are_leaves);
    RUN_TEST(test_role_defaults);
    RUN_TEST(test_node_exposure_and_overrides);
    RUN_TEST(test_ha_implies_mqtt);
    RUN_TEST(test_persist_rules);
    RUN_TEST(test_hash_key_is_stable_per_path);
    return UNITY_END();
}
