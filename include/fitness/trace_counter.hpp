#pragma once

/// @file trace_counter.hpp
/// @brief The two engines that count a formula's length-k traces, and the
///        policy (`runtime.trace_counter`) that chooses between them.
///
/// Both count the traces of length exactly k satisfying a formula read over
/// finite traces, with the weak next of ltlf2dfa: `X p` holds at a trace's
/// last step. The DFA engine builds ltlf2dfa's automaton and walks it (see
/// count_traces). The unrolled engine writes the formula out over the
/// positions 0..k-1 as a CNF and has ganak count its models projected on the
/// atom variables. They agree on every count; they differ in what blows up.
/// The automaton of a formula with a deep chain of nexts, such as
/// `G((r & X s) -> X^14 g)`, can take ltlf2dfa past its timeout, while the
/// unrolling grows only linearly in k.

#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "config/enums.hpp"
#include "fitness/transfer_matrix.hpp"

class Formula;

/// A formula unrolled over a bounded trace, in CNF. Variable 1 is the constant
/// true (it has a unit clause). The shown variables are the atom variables the
/// clauses mention; the models of the clauses projected on them are the
/// traces, restricted to those variables, that satisfy the formula.
struct UnrolledCnf {
    /// The number of variables, the highest index in use.
    std::size_t m_n_variables = 0;
    /// The clauses, each a list of non-zero literals.
    std::vector<std::vector<int>> m_clauses;
    /// The atom variables the clauses mention, the projection set.
    std::vector<int> m_shown;
    /// The atom variables the clauses do not mention, each free in every
    /// model, so that the trace count is the projected count times
    /// 2^m_n_unused_atom_variables.
    std::size_t m_n_unused_atom_variables = 0;
    /// The distinct atoms of the formula, the constants true and false aside.
    std::size_t m_n_atoms = 0;
    /// Set where the formula folds to a constant over traces of this length,
    /// in which case the clauses are not needed.
    std::optional<bool> m_constant;
};

/// Unrolls @p formula over the positions 0..step_count-1, with the semantics
/// of ltlf2dfa: X is weak (true past the last position); at position k, G, W
/// and R hold and F, U do not. Each subformula is encoded once per position by
/// Tseitin, with constants folded, and structurally equal subformulae share
/// their variables. The temporal operators are built from the last position
/// backwards, and the whole walk is iterative, so neither the formula's depth
/// nor k reaches the call stack.
/// @param formula A formula over Formula's kinds; the atoms `true` and
///                `false` are the constants
/// @param step_count The trace length k, at least 1
UnrolledCnf unroll_ltlf(const Formula& formula, std::size_t step_count);

/// The DIMACS text ganak reads for @p cnf: a `c t pmc` header and a
/// `c p show` projection line over the shown variables.
std::string unrolled_dimacs(const UnrolledCnf& cnf);

/// Counts the length-k traces over @p n_total_atoms atoms satisfying @p ltl by
/// the unrolling and one ganak exec, under the counting timeout
/// (set_ltl2tgba_timeout). Atoms of the universe that the formula does not
/// mention multiply the count by 2^(free * k), as the DFA path's per-step
/// weights do. k = 0 counts 0: LTLf has no empty trace.
///
/// A ganak exec over budget, killed by a signal or failing otherwise throws
/// Ltl2tgbaAbandoned, as the DFA path does, and is memoised on the formula and
/// k so that it is not paid again. A formula the parser cannot read throws
/// std::invalid_argument. Both engines read the text with Formula's grammar
/// (the DFA path sends ltlf2dfa formula_key::canonical, a rendering of the
/// parse), so they agree where that grammar differs from Spot's.
Count count_traces_unrolled(const std::string& ltl, std::size_t n_total_atoms,
                            std::size_t step_count);

/// Counts the same traces through ltlf2dfa's automaton:
/// build_transfer_system_from_ltl then count_traces.
Count count_traces_dfa(const std::string& ltl, std::size_t n_total_atoms,
                       std::size_t step_count);

/// The features of a formula's shape that the `shape` policy reads.
struct FormulaShape {
    /// The most X operators on one path from the root to a leaf.
    std::size_t m_next_depth = 0;
    /// The most temporal operators (X, F, G, U, R, W) on one path from the
    /// root to a leaf: 0 for a formula with none.
    std::size_t m_temporal_depth = 0;
    /// The distinct atoms, the constants aside.
    std::size_t m_n_atoms = 0;
    /// The number of nodes.
    std::size_t m_size = 0;
};

/// The shape of @p formula.
FormulaShape formula_shape(const Formula& formula);

/// The X depth from which the `shape` policy counts by unrolling.
///
/// Measured on 1,949 formulas captured from 18 specifications at k = 20
/// with a 60 s timeout: ltlf2dfa's time rises with the X depth (Spearman
/// 0.54 against log time) and the unrolled counter's with the CNF size
/// (0.64), not the X depth. On 40 arbiter formulas with their X chains cut
/// to each depth, ltlf2dfa's 90th percentile is under 0.5 s to depth 11,
/// 8.7 s at 12 and 60 s at 14, while the unrolled counter's stays under
/// 2 s. A threshold of 12 costs 6,984 s on the 1,949 formulas, against
/// 6,823 s for an oracle, 12,425 s for ltlf2dfa alone and 12,929 s for
/// unrolling alone; a race matches the oracle's wall time at twice its CPU.
inline constexpr std::size_t k_shape_unrolled_min_next_depth = 12;

/// The engine the `shape` policy picks for a formula of @p shape: never Race
/// or Shape. Unrolled at an X depth of at least
/// k_shape_unrolled_min_next_depth, Dfa otherwise.
TraceCounter choose_trace_counter(const FormulaShape& shape);

/// Sets the process-global policy, from RuntimeConfig::trace_counter.
void set_trace_counter(TraceCounter counter);

/// The process-global policy.
TraceCounter trace_counter();

/// Counts the length-k traces of @p ltl by the engine the policy selects (see
/// TraceCounter). Throws Ltl2tgbaAbandoned when the selected engine abandons
/// the count, or, under Race, when both do.
Count count_traces_by_policy(const std::string& ltl, std::size_t n_total_atoms,
                             std::size_t step_count);

/// Which engine answered each count, and the wall time spent in each engine,
/// for the run manifest's `trace_counter` block. Times include a race's
/// losing side up to its kill.
struct TraceCounterStats {
    /// Counts each engine answered.
    inline static std::size_t n_dfa_answers = 0;
    inline static std::size_t n_unrolled_answers = 0;
    /// Wall seconds spent in each engine, answered or not.
    inline static double dfa_s = 0.0;
    inline static double unrolled_s = 0.0;
    /// Counts that no engine answered, scored as unknown.
    inline static std::size_t n_abandoned = 0;
    /// Formulae the unrolled engine could not parse, counted by the DFA.
    inline static std::size_t n_unparsed = 0;
    /// The unrolled engine's ganak execs: the `tool_calls.ganak_unrolled`
    /// row.
    inline static std::size_t n_ganak_calls = 0;
    /// Abandonments answered from the memo without an exec.
    inline static std::size_t n_ganak_memo_hits = 0;
    inline static std::size_t n_ganak_timeouts = 0;
    inline static std::size_t n_ganak_killed = 0;
    inline static double ganak_s = 0.0;
    inline static double ganak_cpu_s = 0.0;
    /// Guards every field above.
    inline static std::mutex mutex;
};
