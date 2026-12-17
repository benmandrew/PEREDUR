#pragma once

/// @file deadline.hpp
/// @brief The run deadline under `[genetic] deadline_mode = "finish"`: the
///        search is cancelled at a stop time and the end of the run is cut
///        short at an end time, so that the run has written its output by
///        `max_wall_s`.
///
/// Under the default `deadline_mode = "generation"`, `max_wall_s` ends the
/// search at the first generation boundary past it and interrupts nothing
/// (SearchBudget). Under "finish" a RunDeadline watches two times, measured
/// from the start of the run:
///
/// - At the *stop time*, `max_wall_s - end_reserve_s`, it sets the flag that
///   run_generations installs as the search's RunCancelScope. Every exec the
///   search has in flight is killed, and the generation it was in is
///   discarded: the run goes on from the last generation it completed, whose
///   members were scored, gated and accumulated in full.
/// - At the *end time*, part of the reserve later, the checks left in the end
///   of the run answer without a solver call, each in the direction that
///   keeps every verified repair: a pending implication check reads as not
///   implied, as a timed-out one does, so the output keeps a repair it could
///   not prove subsumed, and a climb step reads as refused, so the climb stays
///   on a repair that already passed the gate.
///
/// Until the stop time nothing is interrupted and nothing reads a clock, so a
/// run that ends before it is the run "generation" mode gives.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>

struct GeneticConfig;

/// What the run deadline did, for the `deadline` block of `run.json`. Process
/// wide, as the other end-of-run counters are.
struct DeadlineStats {
    /// Seconds from the start of the run to the stop and end times; both zero
    /// with no deadline.
    inline static double stop_s{0.0};
    inline static double end_s{0.0};
    /// Whether the deadline ended the search, by cancelling a generation or at
    /// the head of one.
    inline static bool stopped_search{false};
    /// The generation the cancellation discarded, or zero where none was.
    inline static std::size_t discarded_generation{0};
    /// Seconds the discarded generation had run when it was cancelled.
    inline static double discarded_s{0.0};
    /// Seconds from the stop flag to the search returning: how long the
    /// cancelled work took to unwind.
    inline static double cancel_latency_s{0.0};
    /// Implication checks the end time answered without a solver call.
    inline static std::atomic<std::size_t> unchecked_implications{0};
    /// Climb steps the end time refused without a solver call.
    inline static std::atomic<std::size_t> refused_climb_steps{0};
};

/// The two deadlines of `deadline_mode = "finish"`, set on their own watcher
/// thread. An inactive RunDeadline (any other configuration) starts no thread
/// and never sets either flag.
class RunDeadline {
   public:
    using Clock = std::chrono::steady_clock;

    /// Measured from @p origin, the start of the run.
    RunDeadline(const GeneticConfig& cfg, Clock::time_point origin);
    ~RunDeadline();
    RunDeadline(const RunDeadline&) = delete;
    RunDeadline& operator=(const RunDeadline&) = delete;
    RunDeadline(RunDeadline&&) = delete;
    RunDeadline& operator=(RunDeadline&&) = delete;

    [[nodiscard]] bool active() const { return m_active; }

    /// Set at the stop time. run_generations installs it as the search's
    /// RunCancelScope.
    [[nodiscard]] const std::atomic<bool>& stop_flag() const { return m_stop; }

    [[nodiscard]] bool stop_reached() const {
        return m_stop.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool end_reached() const {
        return m_end.load(std::memory_order_acquire);
    }

    /// Seconds since the run's origin.
    [[nodiscard]] double elapsed_s() const;

    /// Seconds from the stop flag being set to now, or zero before it is.
    [[nodiscard]] double since_stop_s() const;

    /// The active deadline of the run in progress, or null where there is
    /// none, read by the end of the run's checks.
    [[nodiscard]] static const RunDeadline* current() {
        return s_current.load(std::memory_order_acquire);
    }

    /// Whether the run in progress has passed its end time; false with no
    /// active deadline.
    [[nodiscard]] static bool past_end() {
        const RunDeadline* deadline = current();
        return deadline != nullptr && deadline->end_reached();
    }

    /// The reserve `end_reserve_s` sizes, in seconds: the key itself, or at 0
    /// a twentieth of @p max_wall_s held between 30 and 600 seconds, and
    /// never more than half of @p max_wall_s.
    [[nodiscard]] static std::size_t reserve_s(std::size_t max_wall_s,
                                               std::size_t end_reserve_s);

    /// The part of @p reserve left after the end time for writing the output:
    /// a tenth of it, held between 5 and 60 seconds and never more than half.
    [[nodiscard]] static double tail_s(std::size_t reserve);

   private:
    void watch();

    inline static std::atomic<const RunDeadline*> s_current{nullptr};

    bool m_active = false;
    Clock::time_point m_origin;
    Clock::time_point m_stop_at;
    Clock::time_point m_end_at;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_end{false};
    std::atomic<Clock::rep> m_stopped_at{0};
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_closing = false;
    // Last, so every member it reads is constructed before it starts.
    std::thread m_watcher;
};
