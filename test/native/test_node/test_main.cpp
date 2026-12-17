#include <plc_core.h>
#include <unity.h>

using namespace mplc;

void setUp() {}
void tearDown() {}

static void test_paths() {
    Node root{"plc"};
    Component heating{root, "heating"};
    Component pump{&heating, "pump"};

    char buf[64];
    TEST_ASSERT_EQUAL_UINT(3, root.path(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("plc", buf);
    TEST_ASSERT_EQUAL_UINT(16, pump.path(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("plc/heating/pump", buf);
    TEST_ASSERT_EQUAL_UINT(16, pump.path(nullptr, 0));
}

static void test_path_truncation() {
    Node root{"plc"};
    Component a{root, "heating"};
    char buf[8];
    TEST_ASSERT_EQUAL_UINT(11, a.path(buf, sizeof buf));
    TEST_ASSERT_EQUAL_STRING("plc/hea", buf);
    char tiny[4];
    a.path(tiny, sizeof tiny);
    TEST_ASSERT_EQUAL_STRING("plc", tiny);
    char one[1];
    a.path(one, sizeof one);
    TEST_ASSERT_EQUAL_STRING("", one);
}

static void test_children_in_declaration_order() {
    Node root{"plc"};
    Component a{root, "a"}, b{root, "b"}, c{root, "c"};
    TEST_ASSERT_EQUAL_PTR(&a, root.firstChild());
    TEST_ASSERT_EQUAL_PTR(&b, a.nextSibling());
    TEST_ASSERT_EQUAL_PTR(&c, b.nextSibling());
    TEST_ASSERT_NULL(c.nextSibling());
    TEST_ASSERT_EQUAL_PTR(&root, b.parent());
}

static void test_destroyed_child_unlinks() {
    Node root{"plc"};
    Component a{root, "a"};
    {
        Component b{root, "b"};
        Component c{root, "c"};
    }
    TEST_ASSERT_NULL(a.nextSibling());
    Component d{root, "d"};  // appends after a, not after the dead c
    TEST_ASSERT_EQUAL_PTR(&d, a.nextSibling());
}

static void test_entities_are_nodes() {
    Node root{"plc"};
    Variable<int> v{&root, "v"};
    Component g{root, "g"};
    TEST_ASSERT_EQUAL_PTR(&v, root.firstChild()->asEntity());
    TEST_ASSERT_NULL(g.asEntity());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_paths);
    RUN_TEST(test_path_truncation);
    RUN_TEST(test_children_in_declaration_order);
    RUN_TEST(test_destroyed_child_unlinks);
    RUN_TEST(test_entities_are_nodes);
    return UNITY_END();
}
