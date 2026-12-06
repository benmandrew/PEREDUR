#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

#include "thread_pool.hpp"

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

/// Which order the MRS walk admits guarantee-side parts in (see
/// @ref status_score_mrs). Spec is the index order; Degree is
/// @ref conflict_degree_order, computed once on the input specification and
/// replayed on every candidate, at n(n-1)/2 + n subset queries. Either is
/// constant across a run, which the cache and seed reproducibility need.
enum class MrsAdmissionOrder : std::uint8_t { Spec, Degree };

/// What ends the search (see @ref Config::termination).
///
/// Generations is PEREDUR's own budget: `Config::generations` rounds, whatever
/// they cost. Individuals is AuRUS's, so that the two tools can be given the
/// same budget: its GA stops once `numberOfVisitedIndividuals` reaches
/// `GA_MAX_NUM_INDIVIDUALS`, counted per offspring admitted and checked
/// between offspring. A cap in generations cannot be converted to one in
/// individuals afterwards, as the offspring per generation depend on
/// `population_size`, `selection_rate` and `elitism_rate`.
///
/// `Config::generations` bounds the run under both, as `GA_GENERATIONS` does
/// for AuRUS, and @ref Config::max_wall_s is independent of the choice.
enum class TerminationMode : std::uint8_t { Generations, Individuals };

/// How a realizable parent strengthens under @ref
/// Config::direction_gated_mutation. Towards draws its directed moves from
/// steps_towards the original and rewrites freely otherwise. Free takes no
/// step towards the original and rewrites with the directed arms on, so a slot
/// may move above the original's value. Exchange takes one step towards the
/// original in a slot that differs from it and one weakening in a slot still
/// equal to it, in the same mutation. An unrealizable parent weakens under
/// all three.
enum class GateRealizable : std::uint8_t { Towards, Free, Exchange };

/// How NSGA-II spreads the members of one front (@ref Config::crowding).
/// Objective is Deb's crowding distance in objective space. Specification
/// orders each front by greedy farthest-point selection under the slot
/// Hamming distance between specifications (see diversity.hpp), seeded with
/// every member of the better fronts, so truncation keeps the members of the
/// last front most unlike what is already kept.
enum class Crowding : std::uint8_t { Objective, Specification };

/// Which engine decides a realizability query (@ref
/// Config::realizability_backend). Ltlsynt sends every query to ltlsynt.
/// Symbolic tries the symbolic game first (tools/symgame) and falls back to
/// ltlsynt on any query it declines, times out on or fails. Shadow asks both
/// and ends the run on any query they decide differently, so the backend can be
/// checked against ltlsynt on the queries a real run makes.
enum class RealizabilityBackend : std::uint8_t { Ltlsynt, Symbolic, Shadow };

/// What "specification S implies S'" means for every exact implication query
/// (@ref Config::implication_order): the final implication filter, and the
/// `maximal`, `compare` and `lint-ideals` tools. Implication is
/// `|= (A -> G) -> (A' -> G')` over the two whole lowerings. Pair asks the two
/// sides apart, `|= A' -> A` and `|= G -> G'`, and is a sub-order of it: fewer
/// pairs are comparable, so the maximal set can only grow. On TLSF Pair is
/// section by section (see tlsf_spec_implies). The rule-based machinery
/// (demotion, classify_move, spec_implies_by_rule) is slot-wise, and so already
/// inside both.
enum class ImplicationOrder : std::uint8_t { Implication, Pair };

struct Config {
    std::size_t generations = 10;
    /// Offspring budget for the whole run under
    /// `termination = "individuals"`, ignored under Generations. Zero is
    /// rejected in that mode rather than meaning unlimited.
    ///
    /// An offspring counts when it differs from the parent it was bred from,
    /// which is what AuRUS counts, so a slot whose draws both declined costs
    /// nothing on either side.
    std::size_t max_individuals = 0;
    /// Wall-clock deadline for the whole run in seconds; zero is no deadline.
    /// Independent of @ref termination, and honoured under both.
    ///
    /// The search stops at the first generation boundary or bred offspring past
    /// the deadline and then writes its output normally. A run killed from
    /// outside leaves no `run.json`. Filters, scoring and the final gate are
    /// not interrupted, so a run overruns by what its generation had left.
    std::size_t max_wall_s = 0;
    std::size_t population_size = 200;
    /// Objective weights for the weighted scalar, matching AuRUS's
    /// `Settings.java`: STATUS_FACTOR 0.7, LOST_MODELS_FACTOR and
    /// WON_MODELS_FACTOR 0.1 each (together PEREDUR's one semantic objective),
    /// and SYNTACTIC_FACTOR 0.1. Only the weighted scheme ranks by the scalar.
    double fitness_weight_syntactic = 0.1;
    double fitness_weight_semantic = 0.2;
    double fitness_weight_status = 0.7;
    /// How the status objective grades below realizability (see StatusGrading).
    StatusGrading status_grading = StatusGrading::Mrs;

    /// Which budget ends the search (see TerminationMode).
    TerminationMode termination = TerminationMode::Generations;
    /// Which order the MRS walk admits parts in (see MrsAdmissionOrder). Read
    /// only under StatusGrading::Mrs.
    MrsAdmissionOrder mrs_admission_order = MrsAdmissionOrder::Degree;
    std::size_t default_model_counting_bound = 20;
    bool run_implication_filter = true;
    /// What the final implication filter means by one specification implying
    /// another (see ImplicationOrder). Pair since 2026-12-04.
    ImplicationOrder implication_order = ImplicationOrder::Pair;
    /// Drop each candidate carrying a guarantee that holds on every trace its
    /// own assumptions admit: a gutted repair the assumption-free vacuity test
    /// passes. Per generation and at the output gate.
    bool assumption_vacuity = true;
    /// Strengthen each gated FRETISH repair towards the original before the
    /// final filters, one proved step at a time, keeping a step only where the
    /// result still passes the output gate.
    bool climb_output = false;
    /// Climbs per repair under climb_output. The first tries the steps in slot
    /// order and each later one under a fixed pseudo-random step priority of
    /// its own (order_steps in `genetic/climb.hpp`); every distinct result
    /// goes on to the final filters. None draws a random number.
    std::size_t climb_orders = 1;
    /// Under climb_output, a round in which no step passes goes on to Site
    /// steps, which move one formula field part of the way to its target at a
    /// subformula (`genetic/formula_sites.hpp`).
    bool climb_formula_sites = false;
    /// FRETISH only: after deduplication, drop each offspring proved stronger
    /// than a parent that an unrealizable query already asked proves
    /// unrealizable (RealizabilityChecker::proved_unrealizable). Off, nothing
    /// is recorded and no stage runs.
    bool parent_verdict_filter = false;
    std::chrono::milliseconds black_timeout{1000};
    /// Per-call wall-clock budget for ltlsynt realizability checks; 0 disables
    /// it. ltlsynt has no internal timeout, and the search occasionally builds
    /// queries that run for minutes. A call over budget is killed and reported
    /// as undecided: no repair is admitted on it, and the well-separation check
    /// rejects the candidate. An undecided verdict is memoised like any other
    /// (see RealizabilityChecker), so a formula abandoned once stays undecided
    /// for the rest of the run.
    std::chrono::milliseconds ltlsynt_timeout{10'000};
    /// How long a query's first ltlsynt attempt, with SPOT's default
    /// decomposition, may run before it is killed and the query is asked again
    /// with `--decompose=no` in what is left of ltlsynt_timeout; 0, or a value
    /// at or above that timeout, asks once for the whole budget. Neither
    /// setting wins alone: on SPOT 2.16.1, lift's slow queries finish without
    /// decomposition in a fraction of the time, while 21 of liquid-mixer's
    /// 5 ms queries time out.
    std::chrono::milliseconds ltlsynt_decompose_budget{1'000};
    /// Per-call wall-clock budget for the ltl2tgba model-counting exec; 0
    /// disables it. The deterministic (-D) construction can blow up
    /// super-exponentially on deeply nested formulae (multi-GB, minutes to
    /// hours). A call over budget is killed and the requirement pair it was
    /// counting scores 0, as unknown, leaving the individual in the run. Looser
    /// than the ltlsynt budget because a legitimate determinisation can take
    /// tens of seconds.
    std::chrono::milliseconds ltl2tgba_timeout{60'000};
    /// Per-call wall-clock budget for each ltlfilt exec. Its passes can blow up
    /// on the deep nested-X conjunctions the search builds, and an abandoned
    /// call costs one undecided query, never an individual.
    std::chrono::milliseconds ltlfilt_timeout{10'000};
    /// Print the CPU-attribution report (own code against the external tools,
    /// via getrusage and per-tool wait4). Set by `peredur --cpu-report` alone:
    /// it asks about one interactive run rather than about the search, so it is
    /// not a TOML key.
    bool report_cpu_timing = false;
    /// Print the filter report and the engine-internal counters at exit. Set
    /// by `peredur --diagnostics` alone, like report_cpu_timing. Every figure
    /// is also written to `<output-dir>/run.json` on every successful run.
    bool report_diagnostics = false;
    /// Follow the closing count with what each written repair changed: the
    /// formulae it dropped and the ones it put in their place. Set by
    /// `peredur --repair-summary` alone, like report_cpu_timing.
    bool report_repair_summary = false;
    SelectionScheme selection_scheme = SelectionScheme::Nsga2Apportion;
    /// Under NSGA-II on the FRETISH path, move a realizable candidate one front
    /// down when a rule proves another realizable candidate in the pool
    /// strictly stronger (see "Maximality demotion" in docs/dev/algorithm.md).
    bool maximality_demotion = false;
    /// Under NSGA-II on the FRETISH path, how a front is spread (see
    /// Crowding). Objective by default. Draws nothing either way.
    Crowding crowding = Crowding::Objective;
    /// Under NSGA-II on the FRETISH path, rank by one more objective: minus
    /// the number of accumulated repairs that rule-imply a realizable
    /// candidate, and 0 for an unrealizable one (see "Diversity mechanisms" in
    /// docs/dev/algorithm.md). Off by default. Draws nothing.
    bool novelty = false;
    /// Under NSGA-II on the FRETISH path, order each front by the novelty
    /// count first (fewer accumulated repairs rule-implying a realizable
    /// candidate ranks better), then by crowding (see "Diversity mechanisms" in
    /// docs/dev/algorithm.md). Ranking across fronts is unchanged. Off by
    /// default; refused together with novelty. Draws nothing.
    bool novelty_tiebreak = false;
    /// FRETISH only: seed the search with the original plus one-step
    /// weakenings spread round-robin over the guarantees its MRS walk refused
    /// and its weakenable assumptions, in place of population_size copies of
    /// the original. Off by default; off, it draws nothing.
    bool spread_init = false;
    /// With maximality_demotion on, remove a flagged candidate from the
    /// survivor pool instead of moving it one front down. The candidate proved
    /// stronger stays, so the pool cannot empty. The parent ordering still
    /// demotes (see "Maximality demotion" in docs/dev/algorithm.md). Requires
    /// maximality_demotion.
    bool maximality_removal = false;
    double selection_rate = 0.5;
    /// The top elitism_rate fraction of the population carries over into the
    /// next generation verbatim, bypassing crossover, mutation and the
    /// offspring filters. Must be strictly less than selection_rate, as the
    /// elites are a subset of the selected parents. The output gate still
    /// screens what elites carry in.
    double elitism_rate = 0.1;
    double crossover_rate = 0.1;
    /// FRETISH only: of the crossovers on an offspring mutation left unchanged
    /// whose two parents both carry a realizability verdict, the fraction that
    /// take the order crossover (include/genetic/order_crossover.hpp) in place
    /// of the subformula graft: a join of two realizable parents, a meet of two
    /// unrealizable ones, and path relinking between one of each. Read before
    /// the RandomSource is drawn, so at 0 the search draws as it did before the
    /// arm existed.
    double p_order_crossover = 0.0;
    double mutation_rate = 1.0;
    double p_trigger = 0.5;
    double p_response = 0.5;
    double p_timing = 0.15;
    /// FRETISH only: per-requirement probability of moving the condition type
    /// along its implication order. Continual implies Trigger for every scope
    /// and every timing, so strengthening picks Continual and weakening
    /// Trigger. The two coincide at `always` under a plain scope and at
    /// `eventually` under an `only` one, and differ strictly elsewhere.
    double p_condition_type = 0.15;
    /// FRETISH only: per-requirement probability of moving the scope along its
    /// implication order. That order depends on the timing and the condition
    /// type, since a scope boundary relaxes a bounded obligation but tightens
    /// an unbounded one; scope_edges in src/requirement.cpp holds the table. A
    /// move onto a non-Global scope needs a declared mode.
    double p_scope = 0.15;
    /// FRETISH only: per-requirement probability of rewriting the stop
    /// condition of an `until` or `before` timing. The stop occurs positively
    /// in `until` and negatively in `before`, so a directional rewrite moves it
    /// the opposite way under `before`. The arm is read only on a requirement
    /// holding a stop timing, before the RandomSource is touched, so it costs
    /// no draw on a specification without one.
    double p_stop = 0.15;
    /// Probability that a rewrite is a *monotone* one (monotone_rewrite,
    /// include/genetic/monotone.hpp), whose result is comparable to the formula
    /// it replaces under implication. The general rewriters leave the
    /// implication order.
    ///
    /// On the TLSF path it is a third rewrite arm for a chosen section formula,
    /// offered ahead of the temporal and propositional ones, and the direction
    /// is a fair coin. On the FRETISH path it is offered inside the p_response
    /// and p_trigger arms, so it changes which rewrite fires and not how often
    /// one does, and the direction is the requirement's own. The FRETISH arm
    /// sits out a field whose polarity in the lowered requirement is not
    /// determinate: a trigger's rising edge `(!c & Xc)` holds its condition at
    /// both polarities, and `after n ticks` does the same to its response.
    double p_monotone = 0.25;
    /// Shared by both modes: append a new environment assumption (over input
    /// atoms) rather than rewriting an existing requirement or formula. This
    /// repairs unrealizability that needs a stronger environment (such as a
    /// fairness assumption), which the rewrite-only operators cannot express.
    double p_add_assumption = 0.05;
    /// The mirror of p_add_assumption, shared by both modes: delete one
    /// guarantee rather than rewriting it. Some repairs are unreachable
    /// without it. A deleted guarantee is tombstoned in place rather than
    /// erased, so that comparisons against the original stay aligned; see
    /// Requirement::m_removed.
    ///
    /// The operators are a cascade with early return, p_add_assumption tested
    /// first, so the realised rate is 0.95 × 0.05 = 0.0475. The probability is
    /// read before the RNG is drawn, so at 0 the search runs exactly as it did
    /// before the operator existed.
    double p_remove_guarantee = 0.05;
    /// Of the assumptions p_add_assumption appends, the fraction guarded by a
    /// random input atom rather than by `true`. `G F <input>` is strictly
    /// stronger than `G(c -> F <input>)`, so the unconditional form keeps the
    /// majority of the draw.
    double p_conditional_assumption = 0.25;
    /// FRETISH only: draw a rewrite's slot from where the parent's status
    /// points rather than from every live weakenable slot. An unrealizable
    /// parent draws from the guarantees its MRS walk refused plus every
    /// assumption, and a realizable one from the slots that differ from the
    /// original. An empty list, a crossover offspring, or a run without a
    /// status objective keeps the full list. It filters the list the one draw
    /// indexes, so it costs no draw; off, the stream is the one before it
    /// existed.
    bool blame_targeted_slots = false;
    /// FRETISH only, under blame_targeted_slots: whether a realizable parent's
    /// slot is drawn from the slots that differ from the original. False
    /// leaves a realizable parent every live weakenable slot, while an
    /// unrealizable parent is still narrowed. Costs no draw.
    bool blame_realizable = true;
    /// FRETISH only: aim a mutation's direction by the parent's status where
    /// crossover did not fire. An unrealizable parent keeps the weakening
    /// moves; a realizable one skips add_assumption and remove_guarantee,
    /// draws its directed moves from steps_towards the original, and rewrites
    /// freely otherwise. A free rewrite moving the forbidden way (stronger for
    /// an unrealizable parent, weaker for a realizable one) returns the
    /// parent; an incomparable one is kept. Off, the stream is the one before
    /// it existed.
    bool direction_gated_mutation = false;
    /// FRETISH only, under direction_gated_mutation: a realizable parent's
    /// timing step on a `within n` or `for n` chain moves to the chain's
    /// midpoint rather than to the original's value. Costs no draw.
    bool bisect_steps = false;
    /// FRETISH only, under direction_gated_mutation: how a realizable parent
    /// strengthens (see GateRealizable). Exchange by default since
    /// 2026-11-18; Towards is the behaviour before the key existed, and costs
    /// no draw beyond it.
    GateRealizable gate_realizable = GateRealizable::Exchange;
    /// FRETISH only: weight a rewrite's slot draw by 1 / (1 + c), where c
    /// counts the accumulated repairs whose same slot differs from the
    /// original, so slots the found repairs have not edited are drawn more.
    /// Off by default; off, and while every weight is equal, the draw is the
    /// unweighted one.
    bool slot_coverage = false;
    /// FRETISH only: generations a slot stays tabu for a lineage once that
    /// lineage has flipped realizability on it both ways (a weakening that
    /// made it realizable and a strengthening that made it unrealizable, in
    /// either order). A tabu slot is skipped by the slot draw, which falls
    /// back to the full list where nothing else is left. 0, the default,
    /// keeps no lineage and draws nothing.
    std::size_t flip_tabu = 0;
    /// FRETISH only, under flip_tabu above 0: a flipped slot takes only a
    /// direction-free rewrite, kept where the rule finds the result
    /// incomparable with the parent, in place of being skipped. Off by
    /// default.
    bool flip_sideways = false;
    /// FRETISH only: how far the parent's status scales the choice between a
    /// large move and a single edge, in [0, 1]. Each large move's probability
    /// (removing a guarantee, moving a timing off Always or Eventually, and
    /// the jumps of a tick-count step) is multiplied by
    /// `1 + step_scaling * (1 - 2 * status)`, so a parent far from realizable
    /// takes more of them and one near it fewer. A crossover offspring or a
    /// parent without a status is unscaled. At 0 nothing is read and the
    /// stream is the one before it existed.
    double step_scaling = 0.0;
    /// TLSF-mode mutation: probability of mutating an assumption-side section
    /// (INITIALLY/REQUIRE/ASSUME) rather than a guarantee-side one
    /// (PRESET/ASSERT/GUARANTEE). The guarantee side takes the complement.
    double tlsf_p_assumption = 0.3;
    /// TLSF-mode mutation: once a section formula has been chosen for
    /// rewriting, the probability of applying the temporal-structure mutation
    /// (which may insert, drop, or swap X/F/G/U/R/W operators, following
    /// Brizzio et al.) rather than the skeleton-preserving propositional
    /// rewrite. At 0 the temporal skeleton of existing formulae is never
    /// altered.
    double tlsf_p_temporal = 0.2;
    /// TLSF-mode mutation: of the assumptions p_add_assumption appends, the
    /// fraction that are a copy of an existing live ASSUME conjunct rather
    /// than a fresh one built from the template. Ordinary mutation then edits
    /// the copy on later generations. The template emits at most seven nodes,
    /// far fewer than the assumption-shaped ideals, but it is the only form
    /// that can introduce a fairness property no existing assumption carries.
    /// Falls back to the template when the ASSUME section holds nothing live
    /// to copy.
    double tlsf_p_clone_assumption = 0.25;

    /// TLSF-mode mutation: the probability of moving one live conjunct along
    /// an edge of the section table (tlsf::section_moves) in place of the
    /// formula rewrite. Read before the draw, so at 0 the arm draws nothing.
    double tlsf_p_section_move = 0.0;

    /// PSP-mode mutation: per-requirement probability of moving the pattern
    /// one covering edge along the pattern order of the scope's class.
    double psp_p_pattern = 0.15;
    /// PSP-mode mutation: per-requirement probability of moving the scope
    /// one covering edge along the scope order of the pattern's cell.
    double psp_p_scope_kind = 0.15;
    /// PSP-mode mutation: per-requirement probability of halving or doubling
    /// the count of a bounded pattern, or moving it to a donated count, in
    /// the direction of the move. Draws nothing on a pattern without one.
    double psp_p_count = 0.15;
    /// PSP-mode mutation: per-requirement probabilities of rewriting P, S, Q,
    /// R, T and Z, each along its polarity under p_monotone. A field the
    /// requirement does not read draws nothing.
    double psp_p_p = 0.5;
    double psp_p_s = 0.5;
    double psp_p_q = 0.15;
    double psp_p_r = 0.15;
    double psp_p_t = 0.5;
    double psp_p_z = 0.5;

    /// Scoring thread pool size. The default is available_parallelism(), which
    /// is the hardware concurrency narrowed by the CPU affinity mask and the
    /// cgroup CPU quota where those apply -- so a containerised run is sized by
    /// what the container was given rather than by what the host has.
    std::size_t parallel = available_parallelism();
    /// How many steps past its current one the MRS walk queries ahead, under
    /// both outcomes of each step it has not yet settled, on pool workers that
    /// would otherwise sit idle (see status_score_mrs). 0 turns it off. The
    /// walk still asks every query it asked before, in the same order, so the
    /// score is unchanged; what moves is wall time, and the ltlsynt execs
    /// spent on the branches the walk does not take.
    ///
    /// Depth d keeps up to 2^(d+1) - 2 queries in flight beside the walk's
    /// own, and lets the walk settle up to d + 1 steps per query time where it
    /// settled one. Each deeper level doubles the queries for one more step,
    /// and only one query per level is ever used. Values above 8 read as 8.
    std::size_t mrs_speculation_depth = 2;
    /// The fewest guarantees a FRETISH realizability query needs before the
    /// stored controllers are tried on it ahead of ltlsynt; 0 turns the store
    /// off. Only a controller's pass is believed, so the store never makes a
    /// verdict wrong; it changes a verdict only where ltlsynt's own was wrong,
    /// as SPOT 2.15.1's decomposition was on some queries.
    std::size_t controller_reuse_min_guarantees = 10;
    /// How long, in milliseconds, the input specification's own realizability
    /// query must take at the startup budget screen for the stored controllers
    /// to be tried; 0 tries them whatever it took. A try costs about 20 ms of
    /// controller checks and saves an exec on 30-70% of tries, so it pays only
    /// where execs are slow. The screen took 8-10 ms on liquid-mixer,
    /// valu3s-uc6 and fsm-lmcps, where the store cost a quarter of the wall
    /// time, and 441-452 ms on lift, where it halved it.
    std::chrono::milliseconds controller_reuse_min_screen{40};
    /// How long a lookahead query may keep running once the walk has settled
    /// its branch the other way, before its exec is killed; 0 kills at once.
    /// A query that finishes inside the grace still fills the caches for later
    /// candidates, while one heading for the ltlsynt timeout stops costing
    /// CPU. The walk kills whatever is still running when it returns,
    /// whatever the grace, since it waits for those tasks.
    std::chrono::milliseconds mrs_lookahead_kill_grace{2'000};
    /// Run ltlsynt, ltlfilt, ltl2tgba and autfilt through spot-forkserver, one
    /// forked child of the tool's own code per call, in place of an exec
    /// each. Same answers, without the 4-5 ms of start-up a call; see "Tool
    /// subprocesses" in docs/dev/performance.md. On by default since
    /// 2026-12-05; off reproduces an earlier archive, since a faster call
    /// decides some timeout-bounded queries an exec would not.
    bool spot_server = true;
    /// Whether the config file set runtime.spot_server itself. Not a key:
    /// where the server cannot run, only an explicit request warns, and the
    /// default falls back to execs quietly.
    bool spot_server_explicit = false;
    /// Which engine decides realizability queries; see RealizabilityBackend
    /// and "Symbolic realizability backend" in docs/dev/performance.md.
    RealizabilityBackend realizability_backend = RealizabilityBackend::Ltlsynt;
    /// Per-call wall-clock budget for the symbolic backend; 0 disables it. A
    /// query that overruns it goes to ltlsynt with ltlsynt's own budget.
    std::chrono::milliseconds symbolic_timeout{10'000};
    /// A fitness function that throws (in practice an external tool failing on
    /// one evolved formula) costs that individual rather than the whole run,
    /// and so does a per-generation filter check that throws (see
    /// make_predicate_filter), each stage held to this fraction separately.
    /// Above this fraction of a generation the tooling is broken rather than
    /// the formula, and the run aborts. A single failure is always tolerated,
    /// whatever the population size. 0.15 dates from when an ltl2tgba timeout
    /// dropped its individual, and enough landed in one generation on the heavy
    /// TLSF specifications to trip a 5% bound; a timeout now scores the pair
    /// as unknown (see ltl2tgba_timeout).
    double max_scoring_failure_rate = 0.15;
};

/// Applies every per-tool timeout in `cfg` to the process-global runner
/// singletons. Drivers call this rather than setting the tools they remember,
/// so none runs unbounded whatever the config says.
void apply_tool_timeouts(const Config& cfg);
