// Tests for FixedBlockPool and PoolAllocator.
//
// No framework on purpose: one header, a CHECK macro, and a non-zero exit on
// failure is enough for CI to gate on, and it keeps the repo buildable with
// nothing but a compiler.

#include "pool_allocator.hpp"

#include <cstdio>
#include <list>
#include <set>
#include <string>
#include <vector>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            ++g_failures;                                                \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                \
    } while (0)

static void test_basic_allocate_and_release() {
    pa::FixedBlockPool pool(sizeof(int), 4);
    CHECK(pool.free_count() == 4);
    CHECK(pool.live() == 0);

    void* a = pool.allocate();
    void* b = pool.allocate();
    CHECK(a != nullptr);
    CHECK(b != nullptr);
    CHECK(a != b);
    CHECK(pool.live() == 2);
    CHECK(pool.free_count() == 2);

    pool.deallocate(a);
    CHECK(pool.live() == 1);
    CHECK(pool.free_count() == 3);
}

static void test_exhaustion_returns_null() {
    pa::FixedBlockPool pool(sizeof(int), 2);
    void* a = pool.allocate();
    void* b = pool.allocate();
    CHECK(a != nullptr && b != nullptr);

    // Third request has nothing left to hand out.
    CHECK(pool.allocate() == nullptr);

    // Give one back and the pool recovers.
    pool.deallocate(a);
    CHECK(pool.allocate() != nullptr);
}

static void test_blocks_are_reused() {
    // The point of the pool: a released block comes straight back out, rather
    // than the arena marching forward.
    pa::FixedBlockPool pool(sizeof(int), 8);
    void* first = pool.allocate();
    pool.deallocate(first);
    void* again = pool.allocate();
    CHECK(first == again);
}

static void test_blocks_do_not_overlap() {
    // Every live block must be a distinct, correctly spaced address.
    const std::size_t n = 64;
    pa::FixedBlockPool pool(sizeof(double), n);
    std::set<void*> seen;
    for (std::size_t i = 0; i < n; ++i) {
        void* p = pool.allocate();
        CHECK(p != nullptr);
        CHECK(seen.insert(p).second);  // not handed out twice
        CHECK(pool.owns(p));
    }
    CHECK(seen.size() == n);
}

static void test_alignment_and_min_block_size() {
    // A block smaller than a pointer still has to hold the free-list link.
    pa::FixedBlockPool tiny(1, 4);
    CHECK(tiny.block_size() >= sizeof(void*));

    // Blocks must be aligned for the type they will hold.
    pa::FixedBlockPool pool(sizeof(double), 16, alignof(double));
    for (int i = 0; i < 16; ++i) {
        void* p = pool.allocate();
        CHECK(p != nullptr);
        CHECK(reinterpret_cast<std::uintptr_t>(p) % alignof(double) == 0);
    }
}

static void test_owns_rejects_foreign_pointers() {
    pa::FixedBlockPool pool(sizeof(int), 4);
    int stack_object = 0;
    CHECK(!pool.owns(&stack_object));
    void* p = pool.allocate();
    CHECK(pool.owns(p));
}

static void test_high_water_mark() {
    pa::FixedBlockPool pool(sizeof(int), 8);
    void* a = pool.allocate();
    void* b = pool.allocate();
    void* c = pool.allocate();
    pool.deallocate(b);
    pool.deallocate(c);
    CHECK(pool.high_water() == 3);  // peak, not current
    CHECK(pool.live() == 1);
    pool.deallocate(a);
}

static void test_std_list_uses_the_pool() {
    // std::list allocates one node per element, which is exactly the shape a
    // fixed-block pool serves. This is the real interface test: if the rebind
    // machinery is wrong, this will not compile.
    pa::FixedBlockPool pool(64, 128);

    using Alloc = pa::PoolAllocator<int>;
    std::list<int, Alloc> lst{Alloc(pool)};

    // Baseline AFTER construction, not zero: some standard libraries (MSVC's,
    // for one) allocate a sentinel node up front, while libstdc++ embeds the
    // sentinel in the list object. Both are conforming, so the test measures
    // the change rather than the absolute count.
    const std::size_t base = pool.live();

    for (int i = 0; i < 50; ++i) lst.push_back(i);
    CHECK(pool.live() == base + 50);  // every node came from the arena
    CHECK(lst.size() == 50);

    int sum = 0;
    for (int v : lst) sum += v;
    CHECK(sum == 49 * 50 / 2);        // contents survived intact

    lst.clear();
    CHECK(pool.live() == base);       // every node went back
}

static void test_allocator_falls_back_when_exhausted() {
    // Correctness must not depend on the arena being big enough.
    pa::FixedBlockPool pool(64, 4);
    using Alloc = pa::PoolAllocator<int>;
    std::list<int, Alloc> lst{Alloc(pool)};
    const std::size_t base = pool.live();  // see note above re: sentinel nodes

    for (int i = 0; i < 200; ++i) lst.push_back(i);
    CHECK(lst.size() == 200);

    int sum = 0;
    for (int v : lst) sum += v;
    CHECK(sum == 199 * 200 / 2);

    lst.clear();  // mixed pool/heap release must not corrupt anything
    CHECK(pool.live() == base);
}

static void test_allocator_equality() {
    pa::FixedBlockPool p1(32, 8);
    pa::FixedBlockPool p2(32, 8);
    pa::PoolAllocator<int> a(p1);
    pa::PoolAllocator<int> b(p1);
    pa::PoolAllocator<int> c(p2);
    CHECK(a == b);   // same arena -> interchangeable
    CHECK(a != c);   // different arena -> not

    // Rebinding to another type must stay on the same arena.
    pa::PoolAllocator<double> d(a);
    CHECK(d.pool() == a.pool());
}

int main() {
    test_basic_allocate_and_release();
    test_exhaustion_returns_null();
    test_blocks_are_reused();
    test_blocks_do_not_overlap();
    test_alignment_and_min_block_size();
    test_owns_rejects_foreign_pointers();
    test_high_water_mark();
    test_std_list_uses_the_pool();
    test_allocator_falls_back_when_exhausted();
    test_allocator_equality();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
