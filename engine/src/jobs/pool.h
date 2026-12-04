#pragma once

// Engine job pool (docs/architecture/07-threading-memory.md, "Планировщик задач").
// The only threads of the engine besides main/RPC: games and subsystems never start their own.
//
// - parallel_for: fork-join over an index range; the calling thread participates and returns
//   when every chunk is done. Used by the system scheduler and by games (VfEngineApi).
// - spawn/wait: background jobs by priority class; wait() helps by running queued jobs.
// - Bounded lock-free queues (no unbounded growth); a full queue runs the job inline.
// - threads == 1 means no workers: everything runs on the calling thread, in order.

#include "core/types.h"

#include <atomic>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>

namespace vf::jobs {

using JobFn = void (*)(void* user);
using RangeFn = void (*)(u32 begin, u32 end, void* user);

constexpr u32 kPriorityCount = 5; // VF_PRIORITY_CRITICAL .. VF_PRIORITY_IDLE
constexpr u32 kQueueCapacity = 4096;
constexpr u32 kMaxThreads = 64;

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // padding from alignas: intended (head/tail on separate cache lines)
#endif

// Bounded MPMC queue (D. Vyukov). Capacity is a power of two.
class JobQueue {
  public:
    using Fn = void (*)(void* user, u64 tag);
    struct Job {
        Fn fn;
        void* user;
        u64 tag;
    };
    JobQueue();
    bool push(const Job& job);
    bool pop(Job* out);

  private:
    struct Cell {
        std::atomic<u64> sequence;
        Job job;
    };
    std::unique_ptr<Cell[]> m_cells;
    alignas(64) std::atomic<u64> m_head{0};
    alignas(64) std::atomic<u64> m_tail{0};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

class Pool {
  public:
    Pool() = default;
    ~Pool();
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    // threads: total threads doing work, including the caller of parallel_for (>= 1).
    void start(u32 threads);
    void stop(); // waits for queued jobs, joins the workers
    u32 thread_count() const { return static_cast<u32>(m_workers.size()) + 1; }
    static u32 default_thread_count();

    // Runs fn over [0, count) in chunks of `grain` (0 = 1). Chunks may run on any thread in any
    // order; returns after all of them finished. Safe to call from inside a job (nested).
    void parallel_for(u32 count, u32 grain, RangeFn fn, void* user);

    // Background job. Returns a handle for wait(); 0 means the job already ran inline (queue full
    // or no workers).
    u64 spawn(u32 priority, JobFn fn, void* user);
    bool done(u64 handle) const;
    void wait(u64 handle); // helps with queued jobs while waiting
    void wait_idle();      // until no background job is queued or running (e.g. before unloading a dll)

  private:
    struct Batch {
        std::atomic<u32> busy{0};
        std::atomic<u64> gen{0};
        std::atomic<u32> active{0}; // helpers inside run_chunks
        std::atomic<u32> next{0};
        std::atomic<u32> finished{0};
        u32 chunks = 0;
        u32 count = 0;
        u32 grain = 1;
        RangeFn fn = nullptr;
        void* user = nullptr;
    };
    struct Slot {
        std::atomic<u32> busy{0};
        std::atomic<u32> gen{1};
        JobFn fn = nullptr;
        void* user = nullptr;
        Pool* pool = nullptr;
    };
    static constexpr u32 kBatches = 64;
    static constexpr u32 kSlots = 8192;

    void worker_main();
    bool run_one(u32 max_priority); // pops and runs one job of priority <= max_priority
    static void run_chunks(Batch& b);
    static void batch_helper(void* user, u64 tag);
    static void slot_runner(void* user, u64 tag);
    bool push(u32 priority, JobQueue::Fn fn, void* user, u64 tag);

    std::vector<std::thread> m_workers;
    std::unique_ptr<JobQueue[]> m_queues;
    std::unique_ptr<Batch[]> m_batches;
    std::unique_ptr<Slot[]> m_slots;
    std::counting_semaphore<> m_wake{0};
    std::atomic<u32> m_slot_cursor{0};
    std::atomic<u32> m_background{0}; // spawned jobs not yet finished
    std::atomic<bool> m_stop{false};
};

} // namespace vf::jobs
