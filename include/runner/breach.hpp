#pragma once

/// @file runner/breach.hpp
/// @brief Runs tools/breach, which measures how soon random inputs can make a
///        specification's guarantees unmeetable.
///
/// `fitness.status_tiebreak = "breach"` is its one caller. See "Breach
/// tie-break" in docs/dev/performance.md.

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

/// The rounds tools/breach plays before it gives up on a breach.
inline constexpr unsigned k_breach_depth = 5;

/// One specification, lowered for a Mealy system. An atom in neither list
/// belongs to the system.
struct BreachQuery {
    /// The formula a realizability checker would be given.
    std::string m_formula;
    /// The conjunction of the guarantees, over the same atoms.
    std::string m_guarantees;
    std::vector<std::string> m_inputs;
    std::vector<std::string> m_outputs;
};

/// What tools/breach says of one query.
struct BreachResult {
    /// Whether the formula is realizable.
    bool m_realizable = false;
    /// The chance, from 0 to 1, that uniformly random inputs reach, within
    /// k_breach_depth rounds, a state in which the guarantees can no longer be
    /// met and the environment still wins, against the system that best avoids
    /// one. Lower is nearer to realizable.
    double m_play = 1.0;
};

/// Counts over every breach query of the process. Written under the memo's
/// lock.
struct BreachStats {
    inline static std::size_t n_execs = 0;
    inline static std::size_t n_cache_hits = 0;
    inline static std::size_t n_timeouts = 0;
    /// Runs that ended without an answer for any other reason.
    inline static std::size_t n_errors = 0;
    inline static double total_time_s = 0.0;
    inline static double total_cpu_s = 0.0;
};

/// The breach binary: `PEREDUR_BREACH_PATH` when set and non-empty, and
/// otherwise the one this build made.
std::string breach_path();

/// Per-call wall-clock budget (process-global), 0 for none. Set once at
/// startup from RuntimeConfig::breach_timeout.
void set_breach_timeout(std::chrono::milliseconds timeout);

/// What two queries share when they have the same answer up to a renaming of
/// the inputs among themselves and of the outputs among themselves. The memo
/// is keyed on it, so a caller can ask each distinct query once.
std::string breach_key(const BreachQuery& query);

/// Answers @p query, from the memo where it holds the answer, or nullopt where
/// the tool timed out or failed. Such a query is memoised as undecided, as a
/// timed-out ltlsynt query is. Raises ExecCancelled, and nothing else the tool
/// causes.
std::optional<BreachResult> run_breach(const BreachQuery& query);
