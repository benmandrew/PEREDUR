#pragma once

/// @file thread_pool.hpp
/// @brief Fixed-size worker thread pool and the process-lifetime global pool
///        used by all bounded-async dispatch sites.

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>
#include <vector>

#include "solver_calls.hpp"

/// Which of the pool's two queues a task joins. A worker takes a Background
/// task only when no Foreground task is waiting, so work that can wait -- the
/// streaming maximality filter -- fills the slots the search leaves idle
/// without a pool of its own oversubscribing the CPU. A running task is never
/// preempted, so a Foreground task can wait behind at most one Background task
/// per worker.
enum class TaskPriority : std::uint8_t { Foreground, Background };

/// Charges CPU time to a sink for as long as it lives: the calling thread's
/// own, and that of every task the thread launches through run_bounded_async
/// (`bounded_async.hpp`) meanwhile, each task read on the worker that runs it,
/// so time a task spends queued is never charged. A task's charge ends before
/// it reports done, so the sink holds every task's time once the region
/// returns. A task inherits the charge, so the tasks it launches are charged
/// too. A charge to the sink the thread already charges measures nothing, so
/// no time is counted twice. Only the CPU time of this process's threads is
/// counted, not that of the subprocesses they wait on. It draws nothing from
/// a `RandomSource` and changes nothing a task does.
class CpuCharge {
   public:
    /// Charges the calling thread to @p sink, in nanoseconds, until the
    /// destructor runs.
    explicit CpuCharge(std::atomic<std::uint64_t>* sink);
    ~CpuCharge();

    CpuCharge(const CpuCharge&) = delete;
    CpuCharge& operator=(const CpuCharge&) = delete;
    CpuCharge(CpuCharge&&) = delete;
    CpuCharge& operator=(CpuCharge&&) = delete;

    /// The sink the calling thread charges, or null.
    static std::atomic<std::uint64_t>* current();

   private:
    std::atomic<std::uint64_t>* m_previous;
    // Null where this charge measures nothing.
    std::atomic<std::uint64_t>* m_sink;
    std::uint64_t m_start{0};
};

/// Fixed-size pool of worker threads consuming tasks from a shared queue.
/// Unlike std::async(std::launch::async, ...), submitting a task never pays
/// OS thread creation/teardown cost: workers are spawned once and reused for
/// the lifetime of the pool.
class ThreadPool {
   public:
    explicit ThreadPool(std::size_t n_workers);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    /// Queues @p task and returns at once. Nothing reports its completion
    /// or carries its result back: the task does that itself, as
    /// run_bounded_async's tasks do through their completion queue. A task
    /// must not throw, since an exception escaping a worker calls
    /// std::terminate. The task runs under the SolverCallScope tag in force
    /// here, so the solver calls it makes count against the mechanism that
    /// queued it.
    void submit(std::function<void()> task,
                TaskPriority priority = TaskPriority::Foreground) {
        const SolverMechanism mechanism = SolverCallScope::current();
        {
            const std::scoped_lock lock(m_mutex);
            std::queue<Queued>& queue =
                priority == TaskPriority::Foreground ? m_tasks : m_background;
            queue.push({std::move(task), mechanism});
        }
        m_cv.notify_one();
    }

    /// How many workers this pool runs. Filters use it to size their own
    /// in-flight windows, so that one setting governs concurrency rather than
    /// each site reaching for the hardware concurrency independently.
    [[nodiscard]] std::size_t size() const { return m_workers.size(); }

    /// Workers waiting for a task, less the tasks already queued for them to
    /// take. A snapshot that may be stale as soon as it returns, so it can
    /// only decide whether optional work is worth submitting, never whether a
    /// submitted task will start.
    [[nodiscard]] std::size_t idle_workers();

   private:
    /// A task and the solver-call tag of the thread that queued it.
    struct Queued {
        std::function<void()> m_task;
        SolverMechanism m_mechanism = SolverMechanism::Unattributed;
    };

    void worker_loop();

    std::vector<std::thread> m_workers;
    std::queue<Queued> m_tasks;
    std::queue<Queued> m_background;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::size_t m_waiting = 0;
    bool m_stop = false;
};

/// How many workers this process may actually run: the tightest of the hardware
/// concurrency, the CPU affinity mask and the cgroup CPU quota, skipping any
/// bound that cannot be read and never returning 0.
///
/// `std::thread::hardware_concurrency()` alone is wrong under a container.
/// libstdc++ answers it from `sysconf(_SC_NPROCESSORS_ONLN)`, which reports the
/// host's online CPUs and ignores both `--cpuset-cpus` (affinity) and `--cpus`
/// (a cgroup quota), so a pool sized from it oversubscribes a 4-CPU container
/// on a 64-core host 16-fold -- and every worker here also spawns external
/// solver subprocesses. The two extra bounds are Linux-only; elsewhere this is
/// the hardware concurrency, floored at 1.
std::size_t available_parallelism();

/// Sets how many workers global_thread_pool() starts, from
/// RuntimeConfig::parallel. Zero means available_parallelism(), which is also
/// what a caller that never sets it gets. Call once at startup: the pool is
/// built on first use and never resized, so a later call has no effect.
void set_thread_pool_size(std::size_t size);

/// Returns the process-lifetime thread pool shared by all bounded-async
/// dispatch sites, sized by set_thread_pool_size or, failing that, to
/// available_parallelism().
ThreadPool& global_thread_pool();

/// The in-flight window every bounded-async dispatch site should pass to
/// run_bounded_async: twice the global pool's worker count. The window is
/// queue depth ahead of the pool, not extra concurrency -- the pool still runs
/// at most size() tasks at once -- so 2x keeps every worker fed across task
/// completions without queuing unboundedly.
std::size_t dispatch_window();
