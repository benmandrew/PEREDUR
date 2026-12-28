#pragma once

/// @file solver_calls.hpp
/// @brief Attributes each external solver call to the mechanism that asked for
///        it: the run manifest's `solver_calls` block.
///
/// The per-tool counters (RealizabilityChecker, SatisfiabilityChecker,
/// GanakStats, ...) say how often each tool ran. They cannot say which part of
/// the run asked, and the same ltlsynt query can come from scoring, a filter,
/// the output gate or the climb. A thread-local tag set by SolverCallScope
/// names the asking mechanism, and every site that bumps a per-tool call or
/// cache-hit counter also records one here against the tag in force. Summed
/// over the mechanisms, each tool's counts equal its `tool_calls` row.
///
/// The tag follows work onto the global thread pool: ThreadPool::submit reads
/// it on the submitting thread and sets it on the worker for the task. Nothing
/// here draws from a RandomSource or feeds back into a decision.

#include <cstddef>
#include <cstdint>
#include <string_view>

/// The part of a run that asked for a solver call. The innermost
/// SolverCallScope on the calling thread wins.
enum class SolverMechanism : std::uint8_t {
    /// No scope in force: a call no mechanism below claims.
    Unattributed,
    /// The input screen and the budget screen before the search.
    InputScreen,
    /// Breeding: crossover and mutation, the order crossover and the
    /// direction gate among them.
    Breed,
    /// The per-generation `vacuity` filter, and its re-run by the rescue.
    FilterVacuity,
    /// The per-generation `assumption-vacuity` filter.
    FilterAssumptionVacuity,
    /// Any other per-generation predicate filter.
    FilterOther,
    /// The `status` objective, wherever it is evaluated through the fitness
    /// function: generation scoring, the seed population and the rescore.
    ScoringStatus,
    /// The `semantic` objective.
    ScoringSemantic,
    /// Any other objective.
    ScoringOther,
    /// Parent ordering and survivor selection: maximality demotion and
    /// removal, novelty and the crowding distances.
    Selection,
    /// The output gate, per generation and on the final population.
    OutputGate,
    /// The output climb (`filters.climb_output`).
    Climb,
    /// The implication filter streaming over accumulated repairs during the
    /// search, and finishing after it.
    ImplicationStream,
    /// The implication filter's output screens when nothing streams.
    ImplicationFilter,
};

inline constexpr std::size_t k_solver_mechanisms = 14;

/// The external tools counted, one per `tool_calls` row of the manifest.
enum class SolverTool : std::uint8_t {
    Ltl2tgba,
    Ltlfilt,
    Ltlsynt,
    ControllerCheck,
    Black,
    Ganak,
    Symgame,
    /// The unrolled trace counter's ganak execs (fitness/trace_counter.hpp),
    /// apart from the guard counts under Ganak.
    GanakUnrolled,
    /// tools/breach, the status tie-break's measure (runner/breach.hpp).
    Breach,
};

inline constexpr std::size_t k_solver_tools = 9;

/// The mechanism's key in the manifest, in snake case.
const char* solver_mechanism_name(SolverMechanism mechanism);

/// The tool's key in the manifest, matching its `tool_calls` row.
const char* solver_tool_name(SolverTool tool);

/// The mechanism a per-generation predicate filter named @p name counts under.
SolverMechanism filter_mechanism(std::string_view name);

/// The mechanism a fitness objective named @p name counts under.
SolverMechanism objective_mechanism(std::string_view name);

/// Tags the solver calls the current thread makes, while it lives, with a
/// mechanism, restoring the previous tag on destruction.
class SolverCallScope {
   public:
    explicit SolverCallScope(SolverMechanism mechanism);
    ~SolverCallScope();
    SolverCallScope(const SolverCallScope&) = delete;
    SolverCallScope& operator=(const SolverCallScope&) = delete;
    SolverCallScope(SolverCallScope&&) = delete;
    SolverCallScope& operator=(SolverCallScope&&) = delete;

    /// The tag in force on the calling thread.
    static SolverMechanism current();

   private:
    SolverMechanism m_previous;
};

/// Per-mechanism, per-tool counts of executed calls and cache hits. Atomic, so
/// a call site records without holding its runner's lock.
struct SolverCallStats {
    /// One exec of @p tool, counted against the current mechanism.
    static void record_call(SolverTool tool);
    /// One answer of @p tool's memo, counted against the current mechanism.
    static void record_cache_hit(SolverTool tool);
    /// @p cpu_s seconds of a finished exec of @p tool, user plus system time
    /// from the child's rusage, counted against the current mechanism.
    static void record_cpu(SolverTool tool, double cpu_s);

    static std::size_t calls(SolverMechanism mechanism, SolverTool tool);
    static std::size_t cache_hits(SolverMechanism mechanism, SolverTool tool);
    /// Seconds, summed at nanosecond resolution.
    static double cpu_s(SolverMechanism mechanism, SolverTool tool);
};
