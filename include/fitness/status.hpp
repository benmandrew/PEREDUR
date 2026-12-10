#pragma once

/// @file status.hpp
/// @brief Realizability status fitness scores shared by the FRETISH and TLSF
///        front ends: the MRS walk and the AuRUS ladder.

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "config/enums.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"

/// Whether a status score tests its own components before grading, or takes
/// that tier as already decided.
///
/// Skipped exists for the split scoring path, which runs each component's
/// satisfiability query as a dispatch item of its own and applies the tier
/// itself. Testing them twice would either duplicate the queries or serialise
/// them behind the score that guards on them, and the two are the same tier
/// either way.
enum class ComponentCheck : std::uint8_t { Included, Skipped };

/// Some component formula of the candidate is unsatisfiable on its own.
inline constexpr double k_status_component_unsatisfiable = 0.0;
/// Both sides are satisfiable together, but the candidate is not realizable:
/// the level @ref status_score_aurus pays below its top.
inline constexpr double k_status_unrealizable = 0.5;
/// The candidate is realizable. Under @ref status_score_mrs it is also
/// well-separated.
inline constexpr double k_status_realizable = 1.0;

/// Only the guarantee side is satisfiable: the candidate's assumptions cannot
/// hold at all. See @ref status_score_aurus.
inline constexpr double k_status_aurus_guarantees_only = 0.05;
/// Only the assumption side is satisfiable. It sits above the tier opposite
/// because AuRUS ranks it so, an unsatisfiable guarantee side being the half a
/// repair is allowed to rewrite.
inline constexpr double k_status_aurus_assumptions_only = 0.10;
/// Both sides are satisfiable alone and contradict one another.
inline constexpr double k_status_aurus_contradictory = 0.20;

/// Scores a candidate on AuRUS's status ladder, selected by
/// FitnessConfig::status_grading. It exists so an ablation can cross PEREDUR's
/// own grading against the design this search is derived from, which means
/// reproducing the ladder value for value rather than improving on it:
/// `getStatusFitness` and `compute_status` in
/// `AutomataBasedModelCountingSpecificationFitness.java`, AuRUS 3f6f01f.
///
/// The six levels, in the order the queries are asked:
///
///   - both sides unsatisfiable, k_status_component_unsatisfiable (BOTTOM);
///   - @p assumptions unsatisfiable alone, k_status_aurus_guarantees_only;
///   - @p guarantees unsatisfiable alone, k_status_aurus_assumptions_only;
///   - the two contradicting each other, k_status_aurus_contradictory;
///   - jointly satisfiable but not realizable, k_status_unrealizable;
///   - realizable, k_status_realizable.
///
/// Both side queries are asked whatever the first answers, as AuRUS asks them:
/// the second is what separates BOTTOM from the tier above it, and after the
/// first candidate carrying a side it is a lookup in SatisfiabilityChecker's
/// cache. The joint query is asked only where the two sides survive on their
/// own, so it costs nothing on the candidates the ladder has already placed.
///
/// An undecided *satisfiability* query scores k_status_component_unsatisfiable:
/// AuRUS leaves the status UNKNOWN and `getStatusFitness` pays UNKNOWN what it
/// pays BOTTOM. An undecided *realizability* query is the caller's to resolve
/// and lands on k_status_unrealizable, since @p is_realizable answers false.
/// The two differ in AuRUS as they differ here.
///
/// **This scale must not fold well-separation into @p is_realizable**, which is
/// the one place it diverges from @ref status_score_mrs. AuRUS never
/// asks the question: `WellSeparationAnalysis.java` has no caller anywhere in
/// its `src`, so a candidate realizable only by forcing its own assumptions to
/// fail scores full marks there. An arm that folded the query in would grade
/// something AuRUS does not, and would no longer measure what it is named
/// after. Nothing about output correctness changes with it -- the final gate
/// asks the whole correctness table unconditionally, whatever the search scored
/// on.
///
/// There is no per-component tier here, deliberately: AuRUS tests each side as
/// one conjunction, so a candidate holding one incoherent requirement among
/// coherent ones is placed by the side queries rather than dropped to the floor
/// by a test AuRUS does not make.
///
/// @param assumptions   The assumption side as one LTL formula (`true` when the
///                      side is empty)
/// @param guarantees    The guarantee side as one LTL formula
/// @param sat           Satisfiability checker (black)
/// @param is_realizable Consulted only once both sides and their conjunction
///                      are satisfiable, and *without* the well-separation
///                      query the MRS walk folds in
/// @return              One of the six levels above
double status_score_aurus(const std::string& assumptions,
                          const std::string& guarantees,
                          SatisfiabilityChecker& sat,
                          const std::function<bool()>& is_realizable);

/// Decides whether the guarantee-side parts at the given indices are jointly
/// realizable against the full, unchanged environment side. Indices address the
/// caller's own part list, so both front ends share the walk below without
/// sharing a representation of a specification.
///
/// The oracle must fold well-separation in behind realizability, and must
/// resolve an undecided query as false: a timeout must not promote a candidate
/// above one that was decided.
using SubsetRealizability =
    std::function<bool(const std::vector<std::size_t>& indices)>;

/// How often the MRS walk's whole-specification screen ran and what it found,
/// over a run. Every MRS scoring counts, and a fitness-cache hit does not. The
/// output gate re-scores each accumulated and final candidate past the fitness
/// cache, so a candidate the search scored can be counted twice. Reported
/// under `--diagnostics` and in run.json.
struct MrsScreenStats {
    /// Whole-specification queries asked: candidates that passed the
    /// components and had a walk to spare.
    inline static std::atomic<std::size_t> n_screened{0};
    /// Of those, the queries that found the specification unsatisfiable, each
    /// scoring 0 where the walk would have graded it.
    inline static std::atomic<std::size_t> n_unsatisfiable{0};
    /// Of those, the queries left undecided, which pass to the walk.
    inline static std::atomic<std::size_t> n_undecided{0};
};

/// What the MRS walk's lookahead did over a run (see
/// RuntimeConfig::mrs_speculation_depth). Reported under `--diagnostics` and in
/// run.json.
struct MrsSpeculationStats {
    /// Lookahead queries submitted to the pool.
    inline static std::atomic<std::size_t> n_issued{0};
    /// Of those, the ones a worker ran. The rest were cancelled before they
    /// started, because the walk settled a step the other way or reached the
    /// query itself first.
    inline static std::atomic<std::size_t> n_started{0};
    /// Of those started, the ones the walk later asked for itself, finding
    /// the answer cached or waiting for it to land rather than asking twice.
    inline static std::atomic<std::size_t> n_consumed{0};
    /// Of those started, the ones stopped once the walk could no longer read
    /// them: a branch it settled the other way, or a query still running when
    /// it returned. Each one's exec in flight was killed, or its next one never
    /// started, and nothing it was asking was cached.
    inline static std::atomic<std::size_t> n_killed{0};
};

/// Sets how long a lookahead query's exec may run once the MRS walk abandons
/// its branch before it is killed (see
/// RuntimeConfig::mrs_lookahead_kill_grace). Called once at startup.
void set_mrs_lookahead_kill_grace(std::chrono::milliseconds grace);

/// Scores a candidate on the greedy maximal-realizable-subset (MRS) scale,
/// selected by FitnessConfig::status_grading. Below realizability the score is
/// the fraction of the guarantee side that can be kept, which grades a region
/// the retired three-point scale collapsed to one value: over the 21
/// specifications in `examples/` that scale read 0.5 for every one, where this
/// spreads them over 14 distinct values.
///
/// The walk admits parts in @p admission_order, taking each one whose addition
/// leaves the accumulated subset realizable. Order matters, since greedy
/// returns a maximal subset rather than a maximum one, so the score is a lower
/// bound on the true MRS. An empty order means index order, which is what the
/// walk shipped with; FitnessConfig::mrs_admission_order selects what the front
/// ends pass instead.
///
/// Any order works here so long as it is the *same* order for every candidate
/// in a run, which is what keeps the score a deterministic function of the
/// candidate -- the seed reproducibility the `determinism` suite pins requires
/// that, and nothing about index order in particular. It is also what keeps
/// RealizabilityChecker's cache: two candidates differing only at part m ask
/// identical queries at every step before m's position, whatever permutation
/// puts it there. Measured over populations of mutants, every fixed order costs
/// 1.02x to 1.07x index order's ltlsynt execs, against 1.48x for a fresh order
/// per candidate.
///
/// The accumulated indices are kept sorted, so a set of parts reaches the
/// oracle in one order whatever sequence the walk admitted them in. Both front
/// ends build their subset in the order they are handed, so without this the
/// cache would key on the admission sequence rather than on the set.
///
/// Well-separation belongs *inside* @p subset_realizable rather than as a
/// post-hoc cap on a full-marks score. Folding it in costs an ill-separated
/// candidate the part that made it so, and leaves 1.0 meaning realizable for
/// a real reason. Capping instead would need a value just below 1.0, which
/// would rank a candidate that games its own assumptions above one honestly
/// missing a single guarantee. Ill-separation is cheap for mutation to reach
/// and expensive to leave, so that score would be a broad plateau the search
/// settles on.
///
/// The component test runs first and scores k_status_component_unsatisfiable.
/// That tier earns its keep: it costs satisfiability queries rather than
/// synthesis ones, and it fires exactly where the greedy walk would
/// otherwise pay @p n_parts realizability queries to learn nothing.
///
/// A satisfiability query over the whole specification runs after the
/// components and before the walk, and also scores
/// k_status_component_unsatisfiable. It catches requirements that are each
/// satisfiable but contradict one another, which the walk would otherwise pay
/// @p n_parts realizability queries to grade. The per-component queries stay
/// in front of it: they are cheaper, they recur across a population that
/// mostly shares its requirements, and an unsatisfiable component spares the
/// larger query. An undecided whole-specification query passes to the walk;
/// see the definition for why it is read the opposite way to a component.
///
/// An empty guarantee side scores k_status_realizable, matching the shortcut
/// both front ends already apply: no guarantees leaves the implication with a
/// `true` consequent, which is realizable whatever the assumptions say.
///
/// Each step's query depends on the verdict before it, so the walk is a serial
/// chain of synthesis queries on one worker. At @p speculation_depth d > 0 it
/// also submits, as TaskPriority::Background work and only as far as
/// ThreadPool::idle_workers allows, the queries the next d steps would ask
/// under every outcome of the steps not yet settled. They run the same oracle
/// and only warm its cache: the walk still asks every query itself, in the
/// order it always did, and so reads the verdicts it would have read. A
/// lookahead query the walk reaches while it is running is waited for rather
/// than asked twice; one not yet started is cancelled and asked inline, so the
/// walk never waits on a task that needs a free worker. The walk returns only
/// once every lookahead query it started has finished, so the oracle may
/// borrow what it likes from the caller's frame, but it must be safe to call
/// from several threads at once.
///
/// @param components        Formulae to test individually; any one
///                          unsatisfiable scores
///                          k_status_component_unsatisfiable
/// @param n_parts           Number of guarantee-side parts the oracle addresses
/// @param sat               Satisfiability checker (black)
/// @param subset_realizable Realizability of a subset of those parts
/// @param admission_order   Order to admit parts in, projected onto @p n_parts
///                          by @ref project_admission_order; empty means index
///                          order
/// @param whole             The whole specification as one LTL formula, tested
///                          once the components pass; empty skips the query
/// @param speculation_depth How many steps ahead to query; 0 is the serial
///                          walk. See RuntimeConfig::mrs_speculation_depth
/// @param refused           When not null, cleared and then filled with the
///                          parts the walk refused, ascending. It stays empty
///                          when the walk does not run: a failed component, an
///                          unsatisfiable whole specification, or no parts.
///                          Asking for it changes no query and no score
/// @return                  k_status_component_unsatisfiable, or |kept|/n_parts
///                          in [0, 1]; 1.0 exactly when every part is kept
double status_score_mrs(const std::vector<std::string>& components,
                        std::size_t n_parts, SatisfiabilityChecker& sat,
                        const SubsetRealizability& subset_realizable,
                        const std::vector<std::size_t>& admission_order = {},
                        const std::string& whole = {},
                        std::size_t speculation_depth = 0,
                        std::vector<std::size_t>* refused = nullptr);

/// @p reference restricted to a walk over @p n_parts parts: entries addressing
/// a part that no longer exists are dropped, and parts the reference does not
/// cover are appended in index order.
///
/// An order is computed once on the input specification and replayed on every
/// candidate, and mutation moves the part count either way -- a rewritten
/// formula splits into a different number of conjuncts on the TLSF path, and a
/// removed guarantee shortens the walk on the FRETISH one. Projection makes the
/// order total for any @p n_parts rather than leaving the walk to guess, and an
/// empty @p reference projects to index order.
std::vector<std::size_t> project_admission_order(
    const std::vector<std::size_t>& reference, std::size_t n_parts);

/// Parts ordered by ascending pairwise-conflict degree: how many other parts a
/// part cannot be held together with, counted over every pair. Ties keep index
/// order, and a part that is unrealizable on its own sorts last, since no walk
/// can ever keep it.
///
/// This is the min-degree heuristic from constraint satisfaction, and it exists
/// because index order is measurably biased by one structure. Where a single
/// early part conflicts with the rest of the guarantee side, index order admits
/// it first and rejects everything it blocks: on `detector` that keeps 1 part
/// of 7 where deferring it keeps 6. Over populations of mutants across six TLSF
/// specifications this order scores 0.587 against index order's 0.529, at 1.02x
/// the ltlsynt execs, and it scored no lower than index order on any of them.
///
/// Costs n(n-1)/2 + n subset queries, dispatched over the global thread pool:
/// 28 on a 7-part specification, 136 on a 16-part one. That is paid once, by
/// the front end building its fitness function, against a run that scores tens
/// of thousands of candidates.
///
/// Call it from outside the pool. It submits to global_thread_pool() and blocks
/// until those tasks finish, so calling it from a pool worker would wait on a
/// slot that worker is itself holding. Both front ends call it while building
/// their fitness function, which happens on the main thread before any scoring
/// starts.
///
/// @param n_parts           Number of guarantee-side parts the oracle addresses
/// @param subset_realizable Realizability of a subset of those parts, as for
///                          @ref status_score_mrs
/// @return                  A permutation of [0, n_parts)
std::vector<std::size_t> conflict_degree_order(
    std::size_t n_parts, const SubsetRealizability& subset_realizable);

/// A walk order over live guarantee positions, from a reference order over
/// guarantee slots @p slot_order. @p slots maps each position to its slot.
/// Slots the reference does not name sort last, in walk order. Empty where
/// @p slot_order is. The FRETISH and PSP walks both read it.
std::vector<std::size_t> position_order_from_slots(
    const std::vector<std::size_t>& slot_order,
    const std::vector<std::size_t>& slots);

/// Status score of a FRETISH specification. Its components are each
/// requirement's condition and response, tested apart (see
/// specification_status_components). They are a screen that spares the
/// realizability walk a candidate holding a requirement that can never fire or
/// never be honoured, and not a satisfiability test: every conflict they miss,
/// within a requirement or across several through their timings, is left to
/// the walk, which lowers the whole specification.
///
/// Under StatusGrading::Mrs the walk is also screened by the conjunction of
/// every live requirement's lowered formula. Unlike the components, that query
/// does see requirements interact through their timing and scope.
///
/// Under StatusGrading::Mrs the guarantee-side parts are the guarantees
/// themselves, one part each. They are not split further, as the TLSF path
/// splits its sections into conjuncts: a FRETISH guarantee is a Requirement
/// rather than a formula, so splitting one would produce a part no
/// Specification can hold and no realizability query can be built from through
/// RealizabilityChecker::check_realizability. The corpus carries 3 to 5
/// guarantees per specification, so the scale still has 4 to 6 levels.
///
/// @p slot_order addresses guarantees by their index in `m_guarantees` rather
/// than by their position in the walk, which runs over the live guarantees
/// alone. A slot is a stable identity -- a removed requirement keeps its place
/// and is flagged -- so an order computed once on the input specification still
/// names the same guarantees after mutation has removed or restored some of
/// them. Empty means index order. This mapping is untested against a campaign;
/// the measurements behind FitnessConfig::mrs_admission_order are TLSF-path
/// only.
///
/// Under StatusGrading::Aurus neither decomposition is used: the ladder asks
/// about a whole side at a time, so the components are the conjunction of the
/// live assumptions and the conjunction of the live guarantees, each `true`
/// when its side is empty.
///
/// @param specification A specification whose requirements all have m_ltl set
/// @param sat           Satisfiability checker (black)
/// @param real          Realizability checker (ltlsynt)
/// @param grading       Which scale to score on (see StatusGrading)
/// @param slot_order    Guarantee slots in admission order; empty means index
///                      order. Read only under StatusGrading::Mrs
/// @param component_check Whether to test the components here, or take that
///                      tier as decided elsewhere; see ComponentCheck
/// @param speculation_depth The MRS walk's lookahead; see
///                      @ref status_score_mrs. Read only under
///                      StatusGrading::Mrs
/// @param refused_slots When not null, cleared and then filled with the
///                      guarantees the MRS walk refused, as ascending slots of
///                      `m_guarantees` rather than walk positions. Empty
///                      under StatusGrading::Aurus and wherever the walk does
///                      not run (see @ref status_score_mrs)
double specification_status(
    const Specification& specification, SatisfiabilityChecker& sat,
    RealizabilityChecker& real, StatusGrading grading = StatusGrading::Mrs,
    const std::vector<std::size_t>& slot_order = {},
    ComponentCheck component_check = ComponentCheck::Included,
    std::size_t speculation_depth = 0,
    std::vector<std::size_t>* refused_slots = nullptr);

/// The components @ref specification_status tests individually: the condition
/// and the response of each live requirement as two formulae, assumptions
/// before guarantees. Tombstoned requirements are skipped, being no longer part
/// of the specification.
///
/// They are tested apart because a timing can hold the response off past the
/// instant the condition fires: `upon p, within 2 ticks !p` is realizable,
/// though `p & !p` is unsatisfiable. An unsatisfiable condition never fires,
/// and an unsatisfiable response can never be honoured once it does, except
/// under `until` and `before`, whose stop condition can discharge it before it
/// is owed; under those two the response is left out.
///
/// Exposed because each component is one independent `black` call, so a scoring
/// pool can run them concurrently rather than leaving them to the sequential
/// `all_of` inside the score. The score still tests them itself: they guard a
/// walk that costs a synthesis query per guarantee, and hoisting the guard out
/// would spend those queries on candidates it exists to spare. Running them
/// alongside instead leaves the guard reading a warm satisfiability cache.
std::vector<std::string> specification_status_components(
    const Specification& specification);
