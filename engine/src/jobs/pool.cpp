#include "jobs/pool.h"

#include "core/assert.h"
#include "core/profiler.h"

#include <algorithm>
#include <cstdio>
#include <immintrin.h>

namespace vf::jobs {
namespace {

void cpu_relax() {
    _mm_pause();
}

thread_local char t_thread_name[24];

} // namespace

// ---- JobQueue ----

JobQueue::JobQueue() : m_cells(new Cell[kQueueCapacity]) {
    static_assert((kQueueCapacity & (kQueueCapacity - 1)) == 0, "capacity must be a power of two");
    for (u32 i = 0; i < kQueueCapacity; ++i) {
        m_cells[i].sequence.store(i, std::memory_order_relaxed);
    }
}

bool JobQueue::push(const Job& job) {
    u64 pos = m_tail.load(std::memory_order_relaxed);
    for (;;) {
        Cell& cell = m_cells[pos & (kQueueCapacity - 1)];
        const u64 seq = cell.sequence.load(std::memory_order_acquire);
        const i64 diff = static_cast<i64>(seq) - static_cast<i64>(pos);
        if (diff == 0) {
            if (m_tail.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                cell.job = job;
                cell.sequence.store(pos + 1, std::memory_order_release);
                return true;
            }
        } else if (diff < 0) {
            return false; // full
        } else {
            pos = m_tail.load(std::memory_order_relaxed);
        }
    }
}

bool JobQueue::pop(Job* out) {
    u64 pos = m_head.load(std::memory_order_relaxed);
    for (;;) {
        Cell& cell = m_cells[pos & (kQueueCapacity - 1)];
        const u64 seq = cell.sequence.load(std::memory_order_acquire);
        const i64 diff = static_cast<i64>(seq) - static_cast<i64>(pos + 1);
        if (diff == 0) {
            if (m_head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                *out = cell.job;
                cell.sequence.store(pos + kQueueCapacity, std::memory_order_release);
                return true;
            }
        } else if (diff < 0) {
            return false; // empty
        } else {
            pos = m_head.load(std::memory_order_relaxed);
        }
    }
}

// ---- Pool ----

Pool::~Pool() {
    stop();
}

u32 Pool::default_thread_count() {
    // Leave one core for the OS/render thread; at least 1 (inline execution).
    const u32 hw = std::thread::hardware_concurrency();
    return std::clamp<u32>(hw > 1 ? hw - 1 : 1, 1, kMaxThreads);
}

void Pool::start(u32 threads) {
    VF_ASSERT(m_workers.empty(), "jobs::Pool::start called twice");
    threads = std::clamp<u32>(threads, 1, kMaxThreads);
    m_queues.reset(new JobQueue[kPriorityCount]);
    m_batches.reset(new Batch[kBatches]);
    m_slots.reset(new Slot[kSlots]);
    m_stop.store(false);
    m_workers.reserve(threads - 1);
    for (u32 i = 1; i < threads; ++i) {
        m_workers.emplace_back([this, i] {
            std::snprintf(t_thread_name, sizeof(t_thread_name), "vf-worker-%u", i);
            VF_PROFILE_THREAD_NAME(t_thread_name);
            worker_main();
        });
    }
}

void Pool::stop() {
    if (!m_queues) {
        return;
    }
    wait_idle();
    m_stop.store(true);
    m_wake.release(static_cast<std::ptrdiff_t>(m_workers.size()));
    for (std::thread& t : m_workers) {
        t.join();
    }
    m_workers.clear();
}

void Pool::worker_main() {
    for (;;) {
        m_wake.acquire();
        if (m_stop.load()) {
            return;
        }
        // One token per pushed job; the job may already have been taken by a helping thread.
        run_one(kPriorityCount - 1);
    }
}

bool Pool::push(u32 priority, JobQueue::Fn fn, void* user, u64 tag) {
    if (m_workers.empty() || !m_queues[priority].push(JobQueue::Job{fn, user, tag})) {
        return false;
    }
    m_wake.release();
    return true;
}

bool Pool::run_one(u32 max_priority) {
    JobQueue::Job job;
    for (u32 p = 0; p <= max_priority; ++p) {
        if (m_queues[p].pop(&job)) {
            job.fn(job.user, job.tag);
            return true;
        }
    }
    return false;
}

// ---- parallel_for ----

void Pool::run_chunks(Batch& b) {
    for (;;) {
        const u32 c = b.next.fetch_add(1);
        if (c >= b.chunks) {
            return;
        }
        const u32 begin = c * b.grain;
        const u32 end = std::min(b.count, begin + b.grain);
        b.fn(begin, end, b.user);
        b.finished.fetch_add(1);
    }
}

void Pool::batch_helper(void* user, u64 tag) {
    Batch& b = *static_cast<Batch*>(user);
    b.active.fetch_add(1);
    if (b.gen.load() == tag) { // a stale helper of an earlier batch in this slot does nothing
        run_chunks(b);
    }
    b.active.fetch_sub(1);
}

void Pool::parallel_for(u32 count, u32 grain, RangeFn fn, void* user) {
    if (count == 0) {
        return;
    }
    grain = std::max<u32>(grain, 1);
    const u32 chunks = (count + grain - 1) / grain;
    if (chunks == 1 || m_workers.empty()) {
        for (u32 begin = 0; begin < count; begin += grain) {
            fn(begin, std::min(count, begin + grain), user);
        }
        return;
    }
    Batch* b = nullptr;
    for (u32 i = 0; i < kBatches && !b; ++i) {
        u32 expected = 0;
        if (m_batches[i].busy.compare_exchange_strong(expected, 1)) {
            b = &m_batches[i];
        }
    }
    if (!b) { // more nested batches than slots: run inline, still correct
        for (u32 begin = 0; begin < count; begin += grain) {
            fn(begin, std::min(count, begin + grain), user);
        }
        return;
    }
    b->chunks = chunks;
    b->count = count;
    b->grain = grain;
    b->fn = fn;
    b->user = user;
    b->next.store(0);
    b->finished.store(0);
    const u64 gen = b->gen.fetch_add(1) + 1;

    const u32 helpers = std::min<u32>(static_cast<u32>(m_workers.size()), chunks - 1);
    for (u32 i = 0; i < helpers; ++i) {
        if (!push(0, &Pool::batch_helper, b, gen)) {
            break; // the caller takes the remaining chunks
        }
    }
    run_chunks(*b);
    while (b->finished.load() < chunks) {
        cpu_relax(); // chunks claimed by helpers are running right now
    }
    b->gen.fetch_add(1); // late helpers see a stale generation and leave
    while (b->active.load() != 0) {
        cpu_relax();
    }
    b->busy.store(0);
}

// ---- background jobs ----

void Pool::slot_runner(void* user, u64 tag) {
    Slot& s = *static_cast<Slot*>(user);
    (void)tag;
    s.fn(s.user);
    Pool* pool = s.pool;
    s.gen.fetch_add(1); // completes every handle issued for this use of the slot
    s.busy.store(0);
    pool->m_background.fetch_sub(1);
}

u64 Pool::spawn(u32 priority, JobFn fn, void* user) {
    priority = std::min(priority, kPriorityCount - 1);
    if (!m_workers.empty()) {
        for (u32 attempt = 0; attempt < kSlots; ++attempt) {
            const u32 i = m_slot_cursor.fetch_add(1) % kSlots;
            u32 expected = 0;
            if (!m_slots[i].busy.compare_exchange_strong(expected, 1)) {
                continue;
            }
            Slot& s = m_slots[i];
            s.fn = fn;
            s.user = user;
            s.pool = this;
            const u64 handle = (static_cast<u64>(s.gen.load()) << 32) | i;
            m_background.fetch_add(1);
            if (push(priority, &Pool::slot_runner, &s, handle)) {
                return handle;
            }
            m_background.fetch_sub(1);
            s.busy.store(0);
            break;
        }
    }
    fn(user); // no workers, no free slot or the queue is full: run inline
    return 0;
}

bool Pool::done(u64 handle) const {
    if (handle == 0) {
        return true;
    }
    const Slot& s = m_slots[static_cast<u32>(handle) % kSlots];
    return s.gen.load() != static_cast<u32>(handle >> 32);
}

void Pool::wait(u64 handle) {
    while (!done(handle)) {
        if (!run_one(kPriorityCount - 1)) {
            std::this_thread::yield();
        }
    }
}

void Pool::wait_idle() {
    while (m_background.load() != 0) {
        if (!run_one(kPriorityCount - 1)) {
            std::this_thread::yield();
        }
    }
}

} // namespace vf::jobs
