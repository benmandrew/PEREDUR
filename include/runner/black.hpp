#pragma once

/// @file black.hpp
/// @brief Wrapper around the black LTL satisfiability checker, with a
///        memoising SatisfiabilityChecker and a process-lifetime global
///        instance.

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

/// Returns the path to the black binary: `PEREDUR_BLACK_PATH` when that
/// environment variable is set and non-empty, and otherwise the
/// BLACK_EXECUTABLE_PATH preprocessor definition baked in at build time. The
/// environment is read once, on first use.
std::string black_executable_path();

/// Which answer the caller expects, which is what decides whether a query SPOT
/// could not settle is worth escalating to black.
///
/// The two backends fail in opposite directions. black is a bounded model
/// checker, so it finds a model quickly and proves that none exists only by
/// exhausting a completeness bound; SPOT builds an automaton and checks
/// emptiness, at a cost set by the automaton's size rather than by the answer.
/// Escalating an `ExpectSat` query therefore has something to gain -- black is
/// fast on exactly the satisfiable formulae whose automata are large -- while
/// a full black solve of an `ExpectUnsat` one could only answer by exhausting
/// a bound SPOT already failed to build. An implication between two large
/// specifications nearly always fails, though, so its query is nearly always
/// satisfiable, and black is asked for a model with a short budget before SPOT
/// gets its full one. Only that model is taken.
///
/// This is a property of the call site rather than of the formula, so it costs
/// nothing to compute: an implication check is `A & !B` and answers UNSAT
/// exactly when the implication holds, while a vacuity or validity screen
/// answers SAT on all but the candidates it exists to catch. Predicting it
/// from the formula instead would mean predicting the verdict, which is the
/// question being asked.
enum class QueryPolarity : std::uint8_t {
    /// Vacuity, validity and status queries. Escalates to black.
    ExpectSat,
    /// Implication checks, phrased `A & !B`. After a short first look by
    /// SPOT, black is asked for a model, and only a SAT answer is taken from
    /// it; SPOT then gets its full budget. It is never escalated to a full
    /// black solve.
    ExpectUnsat,
};

class SatisfiabilityChecker {
   public:
    inline static std::atomic<std::size_t> n_cache_misses{0};
    inline static std::atomic<std::size_t> n_cache_hits{0};
    /// Calls answered from ltlfilt's constant folding without consulting black.
    inline static std::atomic<std::size_t> n_constant_folded{0};
    /// Calls abandoned because the formula carries a weak-until or
    /// strong-release operator that could not be rewritten away, and black is
    /// unsound on those. Reported as indeterminate, like a timeout. Non-zero
    /// means queries are going unanswered -- check that ltlfilt is reachable.
    inline static std::atomic<std::size_t> n_weak_operator_unresolved{0};
    /// Queries settled by SPOT: its UNSAT, or its SAT once confirmed.
    inline static std::atomic<std::size_t> n_spot_decided{0};
    /// SPOT SAT answers black or automaton emptiness proved UNSAT. Each is
    /// SPOT calling an
    /// unsatisfiable formula satisfiable, as SPOT 2.16.1's
    /// `ltlfilt --satisfiable` did on `G(b -> XXd) & Gb & FG!d` (fixed in
    /// 2.16.2).
    inline static std::atomic<std::size_t> n_spot_sat_refuted{0};
    /// SPOT SAT answers neither black nor automaton emptiness settled in
    /// budget, which are reported undecided.
    inline static std::atomic<std::size_t> n_spot_sat_unconfirmed{0};
    /// SPOT SAT answers confirmed by the accepting run of SPOT's own check,
    /// evaluated against the formula (spot_satisfiable_by_witness), before
    /// black was asked. Counted in n_spot_decided too.
    inline static std::atomic<std::size_t> n_spot_sat_witnessed{0};
    /// black subprocesses actually launched: one per SPOT SAT it confirms,
    /// per `ExpectSat` query SPOT left undecided, and per model probe.
    /// black_model's probes count here too, as they do in the time and
    /// timeout totals below.
    inline static std::atomic<std::size_t> n_black_calls{0};
    /// Queries SPOT left undecided that were not escalated, because their
    /// polarity says black would exhaust its bound and answer nothing.
    inline static std::atomic<std::size_t> n_escalations_declined{0};
    /// `ExpectUnsat` queries answered SAT by the model probe that runs between
    /// SPOT's first look and its full budget.
    inline static std::atomic<std::size_t> n_model_probe_sat{0};
    inline static std::size_t n_timeouts = 0;
    inline static double total_time_s = 0.0;
    /// Child-process CPU time (user+sys), from wait4(); unlike total_time_s
    /// (wall) it excludes time the parent spends blocked waiting on the child.
    inline static double total_cpu_s = 0.0;

    /// Returns true (SAT), false (UNSAT), or nullopt (timed out / unknown).
    ///
    /// SPOT is asked first, and only its UNSAT is final: its SAT is believed
    /// once black finds a model or, failing that, automaton emptiness agrees.
    /// `polarity` decides whether a query SPOT could not settle is escalated
    /// to black. Callers that omit it get `ExpectSat`, which escalates -- the
    /// conservative default, since a spurious escalation costs one subprocess
    /// and a missing one costs an answer.
    std::optional<bool> check_satisfiability(
        const std::string& ltl_formula,
        QueryPolarity polarity = QueryPolarity::ExpectSat);

    /// As check_satisfiability, with black asked first and SPOT not at all.
    /// For a realizability query over no inputs, whose formula is a whole
    /// specification: on `lift-plus-cruise-mini` SPOT's first stage ran out
    /// its 500ms on 2,141 of 3,674 such queries, while black decided them in
    /// a median 28ms. Only a decided answer is cached, so an undecided one
    /// leaves the formula for a later check_satisfiability to try SPOT on.
    std::optional<bool> check_satisfiability_by_black(
        const std::string& ltl_formula);

    void set_timeout(std::chrono::milliseconds timeout) { m_timeout = timeout; }

    /// SPOT's own per-query budget, before any escalation to black. 500ms is
    /// tuned for the search loop; an offline implication sweep wants the same
    /// budget it gives black, since an `ExpectUnsat` query SPOT leaves
    /// undecided is never escalated and reads as "keep both".
    void set_spot_budget(std::chrono::milliseconds budget) {
        m_spot_budget = budget;
    }

    /// The model probe's budget on an `ExpectUnsat` query, which `m_timeout`
    /// may still shorten. The default suits a warm black; a test sets it high
    /// so that black's cold start on a slow runner cannot decide the result.
    void set_model_probe_budget(std::chrono::milliseconds budget) {
        m_model_probe_budget = budget;
    }

   private:
    /// SPOT's first look at an `ExpectUnsat` query, before the model probe.
    /// On `lift` SPOT settles implications between repairs in 30-530ms, and
    /// every one that held inside 230ms, so a first look this long leaves
    /// black's slow case, a valid implication, mostly to SPOT.
    static constexpr std::chrono::milliseconds k_implication_first_look{200};
    /// The formula length from which the first look is skipped. Implication
    /// queries on `lift` run to 1.8k characters and SPOT settles them; on
    /// `pcar-v2-888` and `humanoid-742` they run from 9.5k and SPOT took a
    /// median 0.71s and 7.96s. black finds a model within 70ms at either size,
    /// so the probe leading costs only on a valid implication.
    static constexpr std::size_t k_implication_long_formula = 4096;
    /// The model probe's budget, which `m_timeout` may only shorten. black
    /// found every model it found within 180ms on `lift` and 70ms on
    /// `humanoid-742`, while on a valid implication it runs to whatever budget
    /// it is given, and that is spent before SPOT's second look.
    static constexpr std::chrono::milliseconds k_model_probe_budget{300};

    /// The `ExpectUnsat` route: SPOT's first look, the model probe, then SPOT
    /// at @p spot_budget. Leaves the cache to the caller.
    std::optional<bool> implication_answer(
        const std::string& ltl_formula, std::chrono::milliseconds spot_budget);
    /// SPOT's SAT on @p ltl_formula, checked by black within `m_timeout`
    /// and, if black leaves it undecided, by automaton emptiness within
    /// @p spot_budget. Either check's answer stands; neither leaves the query
    /// undecided. Leaves the cache to the caller.
    std::optional<bool> confirm_spot_sat(const std::string& ltl_formula,
                                         std::chrono::milliseconds spot_budget);
    /// Counts the outcome of checking a SPOT SAT and passes @p answer on.
    static std::optional<bool> count_spot_sat_check(std::optional<bool> answer);
    /// One black solve within @p budget, weak operators rewritten away first.
    /// Leaves the cache to the caller.
    static std::optional<bool> black_answer(const std::string& ltl_formula,
                                            std::chrono::milliseconds budget);

    std::chrono::milliseconds m_timeout{1000};
    std::chrono::milliseconds m_spot_budget{500};
    std::chrono::milliseconds m_model_probe_budget{k_model_probe_budget};
    /// Cache lookups (the common case once the population converges) take a
    /// shared lock so concurrent hits don't serialise on one another; only an
    /// actual insert needs the exclusive lock.
    mutable std::shared_mutex m_cache_mutex;
    std::unordered_map<std::string, std::optional<bool>> m_cache;
};

/// Returns the process-lifetime SatisfiabilityChecker instance. All callers
/// that do not need test isolation should use this instead of constructing
/// their own, so they share the memoisation cache.
SatisfiabilityChecker& global_sat_checker();

/// An ultimately periodic model of an LTL formula, as black prints one: the
/// value of each atom at each state, the last state being followed by state
/// `m_loop`. An atom a state does not name is unconstrained there, which is how
/// black's `undef` is read.
struct LassoModel {
    std::size_t m_loop = 0;
    std::vector<std::unordered_map<std::string, bool>> m_states;
};

/// The model in the JSON `black solve -m -o json` prints, or nullopt for any
/// other result (UNSAT, UNKNOWN) or for output of another shape.
///
/// black reports a `loop` equal to the model's size when it found the model
/// with no obligation left open at the last state, so every continuation
/// satisfies the formula. That continuation is taken to be the last state
/// repeated, which keeps the model within its own states.
std::optional<LassoModel> parse_black_model(const std::string& json);

/// A model of @p ltl_formula from one black solve within @p budget, or nullopt
/// on UNSAT, UNKNOWN, a timeout, or a weak operator that could not be
/// rewritten away. Prepared as `SatisfiabilityChecker` prepares a query: W and
/// M are rewritten in terms of U and R, and the constants respelled. Both
/// rewrites are equivalences, so a model of the query black reads is a model of
/// @p ltl_formula.
std::optional<LassoModel> black_model(const std::string& ltl_formula,
                                      std::chrono::milliseconds budget);
