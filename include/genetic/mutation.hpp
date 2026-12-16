#pragma once

/// @file mutation.hpp
/// @brief Mutation operators for formulae, timing constraints, requirements,
///        and full specifications used in the genetic algorithm.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "genetic/random_source.hpp"
#include "genetic/scored.hpp"
#include "prop_formula.hpp"
#include "requirement.hpp"

struct Config;
struct MutationConfig;

namespace psp {
struct Specification;
}  // namespace psp

/// Draws an index of @p weights with probability proportional to its weight,
/// or nothing where no weight is above 0. One `next_real`, and none where
/// nothing can be drawn, so an entry at weight 0 is never drawn and costs no
/// draw. A mutation draws the one field it rewrites this way.
template <std::size_t N>
std::optional<std::size_t> draw_weighted(const std::array<double, N>& weights,
                                         const RandomSource& random_source) {
    double total = 0.0;
    std::optional<std::size_t> last;
    for (std::size_t i = 0; i < N; ++i) {
        if (weights[i] > 0.0) {
            total += weights[i];
            last = i;
        }
    }
    if (!last.has_value()) {
        return std::nullopt;
    }
    double remaining = random_source.next_real() * total;
    for (std::size_t i = 0; i < N; ++i) {
        if (weights[i] <= 0.0) {
            continue;
        }
        remaining -= weights[i];
        if (remaining < 0.0) {
            return i;
        }
    }
    // Rounding can leave a sliver past the last positive weight.
    return last;
}

/// Draws a literal from @p pool: an atom drawn uniformly, negated on a coin
/// flip. Two draws, in that order.
Formula draw_literal(const std::vector<std::string>& pool,
                     const RandomSource& random_source);

/// Rewrites one node of a formula: the node is drawn uniformly over the
/// formula's non-temporal nodes, and one of its kind's rules is applied.
///
/// - An atom is renamed to another atom of @p atoms, negated, or joined to a
///   drawn anchor literal under a drawn connective, which is what guards a
///   positive literal in one draw. A rename is offered only where @p atoms
///   holds another name, and the graft only where @p atoms is not empty.
/// - `!a` loses its negation, or, where @p atoms is not empty, becomes
///   `anchor op !a`.
/// - `a op b` becomes `a` or `b`, `!(a op' b)` for any connective op', or
///   `a op' b` for a connective op' other than op.
///
/// Every rule changes its node, so the result differs from @p formula.
///
/// @param formula        The formula to mutate
/// @param atoms          Pool of atom names to draw replacements from
/// @param random_source  Random source for branch and selector choices
/// @return               A mutated formula
Formula mutate_formula(const Formula& formula,
                       const std::vector<std::string>& atoms,
                       const RandomSource& random_source);

/// Direction of a mutation within the logical partial order on requirements:
/// Weaken admits more behaviours, Strengthen admits fewer.
enum class Direction : std::uint8_t { Weaken, Strengthen };

/// Mutates a timing constraint by taking a single step through the timing
/// partial order in the direction @p direction.
///
/// Always has no strengthening and Eventually no weakening: each is already the
/// extreme of the order in that direction.
///
/// In the other direction each moves, but only into a timing donated by
/// @p timing_pool, never one conjured from nothing. Both take the same donated
/// set, from opposite sides: each quantified donor contributes `for n ticks`
/// for its own tick count, and a donated Immediately or NextTimepoint
/// contributes itself. With no usable donor the extreme is returned unchanged,
/// so a specification with no interior timing anywhere cannot acquire one.
/// Timings are the same kind of resource as atom names in mutate_formula: drawn
/// from the specification, not invented.
///
/// The steps above are those of the Global order, and @p scope decides what
/// they mean (timing_implies). Under Global and After every step moves in
/// @p direction. The only scopes reverse the order, so the opposite step is
/// taken. A step that is not an edge of @p scope's order returns @p timing
/// unchanged, at the same cost in draws: under In, NotIn and Before a step
/// into Eventually from `next` or `within`, and under the only scopes a step
/// into Always from `until s`, or from `for n` under OnlyIn and OnlyAfter.
///
/// @param timing        The timing value to mutate
/// @param direction     Whether to weaken or strengthen the timing
/// @param scope         The scope of the requirement carrying @p timing
/// @param timing_pool   Timings occurring in the specification, donating the
///                      timings a weakened Always or strengthened Eventually
///                      may take
/// @param random_source Random source for branch and selector choices
/// @return              A mutated timing value
Timing mutate_timing(const Timing& timing, Direction direction, ScopeKind scope,
                     const std::vector<Timing>& timing_pool,
                     const RandomSource& random_source);

/// Collects the distinct timings occurring in @p specification, for use as the
/// @p timing_pool argument of mutate_timing.
std::vector<Timing> collect_timing_pool(const Specification& specification);

/// Mutates one field of a requirement: the response, the trigger, the
/// timing, the stop of an `until` or `before` timing (only where there is
/// one), the condition type or the scope. The field is drawn with
/// draw_weighted, weighted by `p_response`, `p_trigger`, `p_timing`,
/// `p_stop`, `p_condition_type` and `p_scope` of @p cfg, so a field at weight
/// 0 is never drawn and costs no draw. Response atoms are drawn from @p atoms;
/// trigger (condition) and stop atoms only from @p condition_atoms, so that
/// output atoms never leak into a trigger.
///
/// The timing, condition-type and scope moves follow an implication order in
/// @p direction. The response, trigger and stop take a monotone rewrite in
/// the matching direction under `p_monotone`, and a free one otherwise.
///
/// @param requirement     The requirement to mutate
/// @param atoms           Pool of atom names for response mutation
/// @param condition_atoms Pool of atom names for trigger mutation (inputs only)
/// @param direction       Direction applied to the timing, condition type and
///                        scope fields
/// @param timing_pool     Timings donating tick counts to timing mutation
/// @param mode_pool       Declared modes a scope may move onto. Empty leaves
///                        `Global` as the only reachable scope.
/// @param random_source   Random source for branch and selector choices
/// @param cfg             Configuration providing mutation probabilities
/// @return                A mutated requirement
Requirement mutate_requirement(const Requirement& requirement,
                               const std::vector<std::string>& atoms,
                               const std::vector<std::string>& condition_atoms,
                               Direction direction,
                               const std::vector<Timing>& timing_pool,
                               const std::vector<std::string>& mode_pool,
                               const RandomSource& random_source,
                               const MutationConfig& cfg);

struct SlotCoverage;

/// What breeding knows about the parent an offspring descends from, handed to
/// mutate_specification so that it can aim its move. Built per offspring by
/// breed_offspring from the parent's Scored entry. TLSF builds one only under
/// MutationConfig::blame_targeted_slots, and tlsf_mutate reads its status,
/// refused set and original alone.
///
/// Breeding mutates before it crosses over, so the offspring mutation sees is
/// still a copy of this parent.
template <typename Spec>
struct ParentContextT {
    /// The parent's status objective, or nothing when the run scores none.
    std::optional<double> status;
    /// The status reached k_status_realizable: realizable and, under MRS
    /// grading, well-separated.
    bool realizable = false;
    /// The guarantee slots the parent's MRS walk refused (see
    /// ObjectiveRecord::refused). Empty when the walk did not grade it.
    std::vector<std::size_t> refused_guarantees;
    /// The specification the run repairs, which every slot descends from.
    /// Borrowed for the generation, never copied; null when the caller has
    /// none to give.
    const Spec* original = nullptr;
    /// Under MutationConfig::slot_coverage, how many accumulated repairs edited
    /// each slot of the original (diversity.hpp); null otherwise, which leaves
    /// the slot draw unweighted. Borrowed for the generation.
    const SlotCoverage* coverage = nullptr;
    /// Under MutationConfig::flip_tabu, the global slots (assumptions first,
    /// then guarantees) the parent's lineage holds tabu, ascending. Under
    /// MutationConfig::flip_sideways they are rewritten sideways instead of
    /// skipped.
    std::vector<std::size_t> flipped_slots;
};

/// The FRETISH parent context.
using ParentContext = ParentContextT<Specification>;

/// What MutationConfig::flip_tabu and MutationConfig::flip_sideways did over a
/// run. Reported under `--diagnostics` and in run.json.
struct FlipLineageStats {
    /// Realizability flips recorded against a slot of a lineage: an offspring
    /// whose realizability differs from its parent's, once per slot it edited.
    inline static std::atomic<std::size_t> n_flips{0};
    /// Times a slot of a lineage flipped both ways and went tabu.
    inline static std::atomic<std::size_t> n_tabu{0};
    /// Slot draws whose list lost a tabu slot.
    inline static std::atomic<std::size_t> n_skipped{0};
    /// Slot draws whose every slot was tabu, so the full list was kept.
    inline static std::atomic<std::size_t> n_fallbacks{0};
    /// Rewrites of a flipped slot under MutationConfig::flip_sideways.
    inline static std::atomic<std::size_t> n_sideways{0};
    /// Of those, the results kept as incomparable with the parent.
    inline static std::atomic<std::size_t> n_sideways_kept{0};
};

/// What MutationConfig::slot_coverage did over a run. Reported under
/// `--diagnostics` and in run.json.
struct SlotCoverageStats {
    /// Slot draws made with coverage counts at hand.
    inline static std::atomic<std::size_t> n_draws{0};
    /// Of those, the draws whose weights were unequal, so that the weighted
    /// draw replaced the uniform one.
    inline static std::atomic<std::size_t> n_weighted{0};
};

/// How often mutate_specification or tlsf_mutate drew its slot from a
/// targeted list under MutationConfig::blame_targeted_slots, over a run.
/// Reported under
/// `--diagnostics` and in run.json.
struct SlotTargetingStats {
    /// Rewrites whose slot was drawn from a list narrower than every live
    /// weakenable slot.
    inline static std::atomic<std::size_t> n_targeted{0};
};

/// How many mutations a run made, the denominator for the per-arm counts
/// beside it. Reported under `--diagnostics` and in run.json.
struct MutationStats {
    /// Calls of mutate_specification: every FRETISH offspring the
    /// mutation_rate draw sent to mutation.
    inline static std::atomic<std::size_t> n_mutations{0};
    /// Of those, the ones that reached the single `next_index` over the slots
    /// (and, under the gate, the steps): no structural action fired and
    /// something was left to draw. SlotTargetingStats::n_targeted counts a
    /// subset of these.
    inline static std::atomic<std::size_t> n_slot_draws{0};
};

/// What MutationConfig::direction_gated did over a run. Reported under
/// `--diagnostics` and in run.json.
struct DirectionGateStats {
    /// Free rewrites proved to move the forbidden way, each returned as the
    /// parent: stronger than an unrealizable parent, or weaker than a
    /// realizable one.
    inline static std::atomic<std::size_t> n_forbidden{0};
    /// Mutations of a realizable parent that took a step from steps_towards.
    inline static std::atomic<std::size_t> n_steps{0};
    /// Of those steps, the timing steps MutationConfig::bisect_steps moved to
    /// the midpoint of their chain.
    inline static std::atomic<std::size_t> n_bisected{0};
    /// Of those steps, the offspring that scored realizable in the generation
    /// that bred them, as OrderCrossoverStats::n_realizable counts its own.
    inline static std::atomic<std::size_t> n_steps_realizable{0};

    /// Holds @p offspring until the generation is scored where @p stepped says
    /// its mutation took a step; does nothing otherwise.
    static void note_offspring(bool stepped, const Specification& offspring);

    /// Counts each held offspring that @p scored rates realizable, then
    /// forgets them all: an offspring a filter dropped was never scored.
    static void settle(const std::vector<Scored<Specification>>& scored,
                       std::optional<std::size_t> status_index);
    /// The same for a PSP offspring and population.
    static void note_offspring(bool stepped,
                               const psp::Specification& offspring);
    static void settle(const std::vector<Scored<psp::Specification>>& scored,
                       std::optional<std::size_t> status_index);
};

/// What MutationConfig::step_scaling did over a run. Reported under
/// `--diagnostics` and in run.json.
struct StepScalingStats {
    /// Mutations run under a step scale: the key on and the parent carrying a
    /// status.
    inline static std::atomic<std::size_t> n_scaled{0};
    /// Large moves taken under a scale: a removed guarantee, a timing moved off
    /// Always or Eventually, or a tick-count step's jump.
    inline static std::atomic<std::size_t> n_large{0};
    /// Tick-count steps under a scale that took their single edge.
    inline static std::atomic<std::size_t> n_small{0};
    /// Mutations a scale would have applied to had the key been above 0: the
    /// key at 0, and the parent carrying a status. Zero whenever the key is
    /// on.
    inline static std::atomic<std::size_t> n_unscaled{0};
    /// The large moves those unscaled mutations took, counted as n_large
    /// counts them, so that the two rates compare.
    inline static std::atomic<std::size_t> n_unscaled_large{0};
    /// The tick-count steps of those unscaled mutations that took their single
    /// edge.
    inline static std::atomic<std::size_t> n_unscaled_small{0};
};

/// The factor MutationConfig::step_scaling multiplies each large move's
/// probability by, or nothing where the key is off or the parent gave no
/// status. Nothing keeps every arm on the draws it took before the key existed.
///
/// An unscaled mutation that a scale would have applied to, had the key been
/// above 0, is marked tallied: its large moves and single edges are counted
/// for the baseline rate, read off the draws it takes anyway.
struct StepScale {
    std::optional<double> m_factor;
    bool m_tallied = false;

    /// Counts an unscaled move as @p large or as a single edge, where tallied.
    void tally(bool large) const {
        if (!m_tallied) {
            return;
        }
        if (large) {
            StepScalingStats::n_unscaled_large++;
        } else {
            StepScalingStats::n_unscaled_small++;
        }
    }

    /// Counts an unscaled large move with no single edge beside it.
    void tally_large() const {
        if (m_tallied) {
            StepScalingStats::n_unscaled_large++;
        }
    }
};

/// mutate_requirement, reporting through @p free_rewrite (where non-null)
/// whether any field took the general rewrite rather than a move along its
/// order, under the step scale @p scale.
Requirement mutate_requirement_tracked(
    const Requirement& requirement, const std::vector<std::string>& atoms,
    const std::vector<std::string>& condition_atoms, Direction direction,
    const std::vector<Timing>& timing_pool,
    const std::vector<std::string>& mode_pool,
    const RandomSource& random_source, const MutationConfig& cfg,
    bool* free_rewrite, StepScale scale);

/// The slots MutationConfig::blame_targeted_slots narrows a rewrite to, as
/// global indices (assumptions first, then guarantees) drawn from @p
/// weakenable, in its order. Empty means no narrowing: no context, no status, a
/// realizable parent with MutationConfig::blame_realizable off, or a list that
/// would be empty.
///
/// An unrealizable parent keeps the refused guarantees and every assumption,
/// since a guarantee outside every unrealizable core cannot make the
/// specification realizable by weakening, while any assumption can. A
/// realizable parent keeps the slots that differ from @p parent's original,
/// counting an appended assumption as differing, since only those can step
/// back towards it.
///
/// @param specification The specification about to be mutated
/// @param weakenable    Its live weakenable slots, as mutate_specification
///                      collects them
/// @param parent        What breeding knows about the parent
/// @param cfg           Read for MutationConfig::blame_realizable alone
template <typename Spec>
std::vector<std::size_t> targeted_mutation_slots(
    const Spec& specification, const std::vector<std::size_t>& weakenable,
    const ParentContextT<Spec>& parent, const MutationConfig& cfg);

/// Mutates a specification by picking one requirement at random and replacing
/// it with a mutated version. The pool of atom names is taken from the
/// specification's in_atoms and out_atoms, on both sides.
///
/// Under MutationConfig::blame_targeted_slots the requirement is drawn from
/// targeted_mutation_slots where that is not empty. The draw is the same single
/// `next_index` over a shorter list, so the arm adds no draw, though it changes
/// which slot the draw lands on.
///
/// Under MutationConfig::direction_gated, and only where @p parent carries a
/// status, the move follows the parent's status. An
/// unrealizable parent moves as without the gate. A realizable one skips the
/// two structural actions without drawing for them and computes
/// steps_towards its original; one `next_index` then picks among those steps
/// and the slots to rewrite, each counted once, and a rewrite runs with every
/// directed arm at 0, so it is free. A free rewrite is sorted by
/// classify_move: proved stronger than an unrealizable parent or weaker than a
/// realizable one, the parent is returned; incomparable, it is kept. Off, or
/// without a status, the draw stream
/// is the one before the gate existed. Under MutationConfig::bisect_steps a
/// timing step on a `within n` or `for n` chain moves to the chain's midpoint
/// instead of the original's value, at no cost in draws.
///
/// Under MutationConfig::step_scaling, where @p parent carries a status, each
/// large move's probability is multiplied by `1 + step_scaling * (1 - 2 *
/// status)`, capped at 1: removing a guarantee, moving a timing off Always or
/// Eventually (the timing arm's rate scales, since neither has a single edge to
/// take instead), and the jumps of a tick-count step (halving or doubling a
/// count, or leaving the chain), which then share one `next_real` with the
/// single edge. At a factor of 1 every share is the unscaled one, though the
/// tick-count steps draw differently. At 0 the key costs no draw.
///
/// @param specification The specification to mutate (must be non-empty)
/// @param random_source Random source for index and mutation choices
/// @param cfg           Configuration providing mutation probabilities
/// @param parent        What breeding knows about the parent; null aims
///                      nothing
/// @param stepped       Where non-null, set to whether the mutation took a
///                      step from steps_towards under the gate. Draws nothing.
/// @return              A specification with one requirement mutated
/// @throws std::invalid_argument if specification is empty or random_source is
///         not callable
Specification mutate_specification(const Specification& specification,
                                   const RandomSource& random_source,
                                   const Config& cfg,
                                   const ParentContext* parent = nullptr,
                                   bool* stepped = nullptr);
