// Concurrent reads and writes must never observe a torn value.
#include <plc_core.h>
#include <unity.h>

#include <atomic>
#include <cstdio>
#include <thread>

using namespace mplc;

void setUp() {}
void tearDown() {}

static constexpr int kIterations = 200000;

static void test_text_is_never_torn() {
    Node root{"plc"};
    Variable<Text<48>> v{&root, "v", Text<48>("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")};
    const Text<48> a("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    const Text<48> b("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");

    std::atomic<bool> done{false};
    std::atomic<int> torn{0};
    std::thread reader([&] {
        while (!done.load()) {
            const Text<48> t = v.get();
            if (!(t == a) && !(t == b)) torn.fetch_add(1);
        }
    });
    for (int i = 0; i < kIterations; ++i) v = (i & 1) ? a : b;
    done = true;
    reader.join();
    TEST_ASSERT_EQUAL_INT(0, torn.load());
}

struct Pair {
    uint32_t x;
    uint32_t y;  // writers keep y == ~x
};

static void test_small_struct_is_never_torn() {
    Node root{"plc"};
    Variable<Pair> v{&root, "v", Pair{0, ~0u}};
    std::atomic<bool> done{false};
    std::atomic<int> torn{0};
    std::thread reader([&] {
        while (!done.load()) {
            const Pair p = v.get();
            if (p.y != ~p.x) torn.fetch_add(1);
        }
    });
    std::thread writer2([&] {
        for (uint32_t i = 0; i < static_cast<uint32_t>(kIterations); ++i) v = Pair{i * 3, ~(i * 3)};
    });
    for (uint32_t i = 0; i < static_cast<uint32_t>(kIterations); ++i) v = Pair{i, ~i};
    writer2.join();
    done = true;
    reader.join();
    TEST_ASSERT_EQUAL_INT(0, torn.load());
}

static void test_versions_count_every_change() {
    Node root{"plc"};
    Variable<int> v{&root, "v", -1};
    std::thread t1([&] {
        for (int i = 0; i < kIterations; ++i) v = 2 * i;  // even
    });
    std::thread t2([&] {
        for (int i = 0; i < kIterations; ++i) v = 2 * i + 1;  // odd
    });
    t1.join();
    t2.join();
    // Every write changed the value except where a thread rewrote its own previous value
    // (impossible here), so the version can be at most 2 * kIterations and is positive.
    TEST_ASSERT_TRUE(v.version() > 0);
    TEST_ASSERT_TRUE(v.version() <= 2u * kIterations);
}

static void test_concurrent_submit_and_apply() {
    Node root{"plc"};
    Setpoint<int> sp{&root, "sp", 0, Options{.min = 0, .max = 1000000}};
    std::atomic<bool> done{false};
    std::thread remote([&] {
        char buf[16];
        for (int i = 1; i <= kIterations; ++i) {
            std::snprintf(buf, sizeof buf, "%d", i);
            sp.submit(buf);
        }
        done = true;
    });
    int last = 0;
    bool monotonic = true;
    while (!done.load() || sp.hasPending()) {
        if (sp.applyPending()) {
            const int v = sp.get();
            if (v < last) monotonic = false;
            last = v;
        }
    }
    remote.join();
    TEST_ASSERT_TRUE(monotonic);
    TEST_ASSERT_EQUAL_INT(kIterations, sp.get());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_text_is_never_torn);
    RUN_TEST(test_small_struct_is_never_torn);
    RUN_TEST(test_versions_count_every_change);
    RUN_TEST(test_concurrent_submit_and_apply);
    return UNITY_END();
}
