#pragma once

/// @file ganak.hpp
/// @brief Wrapper around the Ganak weighted model counter, used to count
///        satisfying valuations for automaton transitions.

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

#include "fitness/transfer_matrix.hpp"

struct GanakStats {
    inline static std::size_t n_cache_hits = 0;
    inline static std::size_t n_cache_misses = 0;
    inline static double total_time_s = 0.0;
    /// Child-process CPU time (user+sys), from wait4(); unlike total_time_s
    /// (wall) it excludes time the parent spends blocked waiting on the child.
    inline static double total_cpu_s = 0.0;
};

/// Returns the path to the ganak binary: `PEREDUR_GANAK_PATH` when that
/// environment variable is set and non-empty, and otherwise the
/// GANAK_EXECUTABLE_PATH preprocessor definition baked in at build time. The
/// environment is read once, on first use.
std::string ganak_executable_path();

/// When cpu_s_out is non-null it receives the child's user+sys CPU time in
/// seconds (from wait4), letting run_ganak_on_formula attribute CPU to ganak.
Count run_ganak_on_dimacs(const std::string& dimacs_path, unsigned seed = 1,
                          double* cpu_s_out = nullptr);

/// Counts the models of `formula` over the variables it mentions, memoised on
/// the canonical renamed key (`formula_key::renamed`) and the seed.
///
/// The renaming is sound here where it is not for a cached formula, because the
/// value is a number rather than a formula: a count is invariant under a
/// bijection on the atoms, and the free variables of the wider alphabet are
/// multiplied back in by the caller, outside this cache. Two guards differing
/// only in operand order, association or atom naming therefore share one
/// exec, which over nine specifications is 20.3% to 49.5% of the execs a run
/// makes.
///
/// What reaches ganak is `formula_key::canonical`'s rendering rather than the
/// caller's spelling, which keeps the variable set: the caller multiplies the
/// count by two per variable of the wider alphabet, so a normalisation that
/// dropped one would undercount the result by that factor. `ltlfilt
/// --simplify` is such a normalisation and is deliberately not used here.
Count run_ganak_on_formula(const std::string& formula, unsigned seed = 1);

/// Counts the models of a CNF given as DIMACS text, memoised on the text and
/// the seed. count_guard_models reaches it for a guard written as a
/// disjunction of cubes, whose negation is already a CNF.
Count run_ganak_on_dimacs_text(const std::string& dimacs, unsigned seed = 1);

/// The outcome of run_ganak_on_dimacs_text_timed.
struct GanakTimedCount {
    /// The count, unless the exec timed out, a signal killed it or it failed.
    std::optional<Count> m_count;
    bool m_timed_out = false;
    bool m_killed = false;
    /// A non-zero exit, capped output or output with no exact count.
    bool m_failed = false;
    double m_wall_s = 0.0;
    double m_cpu_s = 0.0;
};

/// Counts the models of a CNF given as DIMACS text under a wall-clock budget
/// (0 is none), with no memo and no GanakStats: the unrolled trace counter
/// (fitness/trace_counter.hpp) keeps its own. A timeout, a signal kill and
/// any other failure are reported in the result, never thrown.
GanakTimedCount run_ganak_on_dimacs_text_timed(
    const std::string& dimacs, std::chrono::milliseconds timeout,
    unsigned seed = 1);
