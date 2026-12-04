// Tests of the job pool (engine/src/jobs/pool.*).
#include "jobs/pool.h"
#include "test.h"

#include <atomic>
#include <memory>
#include <vector>

namespace {

using vf::u32;
using vf::u64;

struct Hits {
    std::unique_ptr<std::atomic<u32>[]> counts;
    u32 n;
    explicit Hits(u32 size) : counts(std::make_unique<std::atomic<u32>[]>(size)), n(size) {}
    bool each_once() const {
        for (u32 i = 0; i < n; ++i) {
            if (counts[i].load() != 1) {
                return false;
            }
        }
        return true;
    }
};

void mark(u32 begin, u32 end, void* user) {
    auto* h = static_cast<Hits*>(user);
    for (u32 i = begin; i < end; ++i) {
        h->counts[i].fetch_add(1);
    }
}

struct Nested {
    vf::jobs::Pool* pool;
    Hits* inner; // 64 outer x 100 inner
};

void outer(u32 begin, u32 end, void* user) {
    auto* n = static_cast<Nested*>(user);
    for (u32 i = begin; i < end; ++i) {
        struct Slice {
            Hits* h;
            u32 base;
        } slice{n->inner, i * 100};
        n->pool->parallel_for(
            100, 7,
            [](u32 b, u32 e, void* u) {
                auto* s = static_cast<Slice*>(u);
                for (u32 k = b; k < e; ++k) {
                    s->h->counts[s->base + k].fetch_add(1);
                }
            },
            &slice);
    }
}

void bump(void* user) {
    static_cast<std::atomic<u32>*>(user)->fetch_add(1);
}

void parallel_for_covers(vf::test::Runner& t) {
    t.begin("jobs: parallel_for runs every index exactly once (1 and 4 threads, nested)");
    for (u32 threads : {1u, 4u}) {
        vf::jobs::Pool pool;
        pool.start(threads);
        VF_CHECK(t, pool.thread_count() == threads);
        for (u32 grain : {1u, 3u, 1000u, 100000u}) {
            Hits h(10007);
            pool.parallel_for(h.n, grain, mark, &h);
            VF_CHECK(t, h.each_once());
        }
        for (int round = 0; round < 50; ++round) { // reuse of batch slots
            Hits h(257);
            pool.parallel_for(h.n, 1, mark, &h);
            VF_CHECK(t, h.each_once());
        }
        Hits inner(64 * 100);
        Nested n{&pool, &inner};
        pool.parallel_for(64, 1, outer, &n);
        VF_CHECK(t, inner.each_once());
        pool.parallel_for(0, 1, mark, nullptr); // empty range: no call
    }
}

void background_jobs(vf::test::Runner& t) {
    t.begin("jobs: spawn/wait, inline fallback when full, wait_idle");
    vf::jobs::Pool pool;
    pool.start(4);
    std::atomic<u32> count{0};
    const u64 h = pool.spawn(2, bump, &count);
    pool.wait(h);
    VF_CHECK(t, pool.done(h) && count.load() == 1);
    constexpr u32 kMany = 20000; // more than a queue holds: the rest runs inline
    for (u32 i = 0; i < kMany; ++i) {
        pool.spawn(i % vf::jobs::kPriorityCount, bump, &count);
    }
    pool.wait_idle();
    VF_CHECK(t, count.load() == 1 + kMany);

    vf::jobs::Pool single; // no workers: spawn runs inline and returns 0
    single.start(1);
    VF_CHECK(t, single.spawn(0, bump, &count) == 0 && count.load() == 2 + kMany);
}

} // namespace

void run_jobs_tests(vf::test::Runner& t) {
    parallel_for_covers(t);
    background_jobs(t);
}
