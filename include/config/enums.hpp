#pragma once

/// @file
/// The enum-valued keys of every section, apart from the section structs, so
/// that code naming an enum does not rebuild when a section gains a field.

#include <cstdint>

/// Selection scheme driving parent and survivor selection during evolution.
/// Nsga2Apportion (the default) ranks by Pareto non-domination and crowding
/// distance over the individual objectives. Its survivor step deduplicates the
/// pooled (mu + lambda) parents and offspring, ranks the distinct set, and
/// apportions the target size's slots over it by 1 / (1 + rank) under the
/// largest-remainder (Hamilton) method, so breeding pressure follows rank
/// without discarding any distinct candidate. WeightedAverage ranks by the
/// blended fitness scalar; it converges prematurely and is kept for
/// comparison. Random orders the parents and keeps the (mu + lambda)
/// survivors by a uniform shuffle, ignoring every objective, and is the
/// undirected baseline a search is compared against.
enum class SelectionScheme : std::uint8_t {
    WeightedAverage,
    Nsga2Apportion,
    Random
};

/// What ends the search (see @ref GeneticConfig::termination).
///
/// Generations is PEREDUR's own budget: `GeneticConfig::generations` rounds,
/// whatever they cost. Individuals is AuRUS's, so that the two tools can be
/// given the same budget: its GA stops once `numberOfVisitedIndividuals`
/// reaches `GA_MAX_NUM_INDIVIDUALS`, counted per offspring admitted and checked
/// between offspring. A cap in generations cannot be converted to one in
/// individuals afterwards, as the offspring per generation depend on
/// `population_size`, `selection_rate` and `elitism_rate`.
///
/// `GeneticConfig::generations` bounds the run under both, as `GA_GENERATIONS`
/// does for AuRUS, and @ref GeneticConfig::max_wall_s is independent of the
/// choice.
enum class TerminationMode : std::uint8_t { Generations, Individuals };

/// What @ref GeneticConfig::max_wall_s bounds (@ref
/// GeneticConfig::deadline_mode).
///
/// Generation stops the search at the first generation boundary past the
/// deadline and interrupts nothing, so a run overruns by what its generation
/// and the end of the run had left. Finish ends the run by the deadline: the
/// search is cancelled `end_reserve_s` before it, discarding the generation
/// in flight, and the checks the end of the run still has pending answer
/// without a solver call shortly before it (see genetic/deadline.hpp).
enum class DeadlineMode : std::uint8_t { Generation, Finish };

/// How NSGA-II spreads the members of one front (@ref GeneticConfig::crowding).
/// Objective is Deb's crowding distance in objective space. Specification
/// orders each front by greedy farthest-point selection under the slot
/// Hamming distance between specifications (see diversity.hpp), seeded with
/// every member of the better fronts, so truncation keeps the members of the
/// last front most unlike what is already kept.
enum class Crowding : std::uint8_t { Objective, Specification };

/// How the status objective grades the region below realizability. Mrs (the
/// default) is the greedy maximal-realizable-subset fraction: the guarantee
/// side is split into parts, and the score is the fraction that can be kept
/// while the subset stays realizable against the full environment side.
///
/// Aurus is AuRUS's own six-level ladder, reproduced value for value (see
/// @ref status_score_aurus) so that an ablation can cross PEREDUR's grading
/// against it. It grades by which side of the specification survives on its
/// own, and it is the one scale that does not fold well-separation into its
/// realizability query, as AuRUS never asks that question.
enum class StatusGrading : std::uint8_t { Mrs, Aurus };

/// What separates candidates with the same MRS status when NSGA-II ranks them.
/// None leaves them tied. Breach orders them by how soon random inputs can
/// make their guarantees unmeetable (see @ref breach_refined_statuses).
enum class StatusTiebreak : std::uint8_t { None, Breach };

/// Which order the MRS walk admits guarantee-side parts in (see
/// @ref status_score_mrs). Spec is the index order; Degree is
/// @ref conflict_degree_order, computed once on the input specification and
/// replayed on every candidate, at n(n-1)/2 + n subset queries. Either is
/// constant across a run, which the cache and seed reproducibility need.
enum class MrsAdmissionOrder : std::uint8_t { Spec, Degree };

/// What "specification S implies S'" means for every exact implication query
/// (@ref FilterConfig::implication_order): the final implication filter, and
/// the `maximal`, `compare` and `lint-ideals` tools. Implication is
/// `|= (A -> G) -> (A' -> G')` over the two whole lowerings. Pair asks the two
/// sides apart, `|= A' -> A` and `|= G -> G'`, and is a sub-order of it: fewer
/// pairs are comparable, so the maximal set can only grow. On TLSF Pair is
/// section by section (see tlsf_spec_implies). The rule-based machinery
/// (demotion, classify_move, spec_implies_by_rule) is slot-wise, and so already
/// inside both.
enum class ImplicationOrder : std::uint8_t { Implication, Pair };

/// How a realizable parent strengthens under @ref
/// MutationConfig::direction_gated. Towards draws its directed moves from
/// steps_towards the original and rewrites freely otherwise. Free takes no
/// step towards the original and rewrites with the directed arms on, so a slot
/// may move above the original's value. Exchange takes one step towards the
/// original in a slot that differs from it and one weakening in a slot still
/// equal to it, in the same mutation. An unrealizable parent weakens under
/// all three.
enum class GateRealizable : std::uint8_t { Towards, Free, Exchange };

/// Which engine decides a realizability query (@ref
/// RuntimeConfig::realizability_backend). Ltlsynt sends every query to ltlsynt.
/// Symbolic tries the symbolic game first (tools/symgame) and falls back to
/// ltlsynt on any query it declines, times out on or fails. Shadow asks both
/// and ends the run on any query they decide differently, so the backend can be
/// checked against ltlsynt on the queries a real run makes. Escalate asks
/// ltlsynt first and puts a query it has not decided after
/// RuntimeConfig::symbolic_escalate_after to the symbolic game, resuming
/// ltlsynt when the game gives no verdict.
enum class RealizabilityBackend : std::uint8_t {
    Ltlsynt,
    Symbolic,
    Shadow,
    Escalate
};

/// Which engine counts a formula's length-k traces for semantic similarity
/// (@ref RuntimeConfig::trace_counter; see fitness/trace_counter.hpp). Dfa
/// walks ltlf2dfa's automaton. Unrolled unrolls the formula over the k
/// positions into a CNF and counts it with ganak. Race runs both at once,
/// takes the first answer and kills the other, failing only when both fail.
/// Shape picks one of the first two from the formula's shape
/// (choose_trace_counter).
enum class TraceCounter : std::uint8_t { Dfa, Unrolled, Race, Shape };
