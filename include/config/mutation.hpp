#pragma once

/// @file
/// The `[mutation]` section: the rewrite arms shared by every language, and the
/// FRETISH-only ones.

#include <cstddef>

#include "config/enums.hpp"

/// Mutation arms (`[mutation]`).
struct MutationConfig {
    /// FRETISH only: p_trigger, p_response, p_timing, p_condition_type,
    /// p_scope and p_stop weight the draw of the one field a mutation
    /// rewrites, among the fields the requirement has (draw_weighted). A field
    /// at 0 is never drawn and costs no draw.
    double p_trigger = 0.5;
    double p_response = 0.5;
    double p_timing = 0.15;
    /// FRETISH only: weight of moving the condition type along its
    /// implication order. Continual implies Trigger for every scope
    /// and every timing, so strengthening picks Continual and weakening
    /// Trigger. The two coincide at `always` under a plain scope and at
    /// `eventually` under an `only` one, and differ strictly elsewhere.
    double p_condition_type = 0.15;
    /// FRETISH only: weight of moving the scope along its implication order.
    /// That order depends on the timing and the condition type, since a scope
    /// boundary relaxes a bounded obligation but tightens an unbounded one;
    /// scope_edges in src/requirement.cpp holds the table. A move onto a
    /// non-Global scope needs a declared mode.
    double p_scope = 0.15;
    /// FRETISH only: weight of rewriting the stop condition of an `until` or
    /// `before` timing. The stop occurs positively in `until` and negatively
    /// in `before`, so a directional rewrite moves it the opposite way under
    /// `before`. A requirement without a stop leaves it out of the draw.
    double p_stop = 0.15;
    /// Probability that a rewrite is a *monotone* one (monotone_rewrite,
    /// include/genetic/monotone.hpp), whose result is comparable to the formula
    /// it replaces under implication. The general rewriters leave the
    /// implication order.
    ///
    /// On the TLSF path it is a third rewrite arm for a chosen section formula,
    /// offered ahead of the temporal and propositional ones. On the FRETISH
    /// path it is offered inside the response, trigger and stop rewrites, so
    /// it changes which rewrite fires and not how often one does. On both,
    /// the direction weakens the specification: a guarantee weakens and an
    /// assumption strengthens. The
    /// FRETISH arm sits out a field whose polarity in the lowered requirement
    /// is not determinate: a trigger's rising edge `(!c & Xc)` holds its
    /// condition at both polarities, and `after n ticks` does the same to its
    /// response.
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
    /// Draw a rewrite's slot from where the parent's status points rather
    /// than from every live weakenable slot. An unrealizable parent draws from
    /// the guarantees its MRS walk refused plus every assumption, and a
    /// realizable one from the slots that differ from the original. On TLSF
    /// the side is drawn first and only its list is narrowed. An empty list, a
    /// crossover offspring, or a run without a status objective keeps the full
    /// list. It filters the list the one draw indexes, so it costs no draw;
    /// off, the stream is the one before it existed.
    bool blame_targeted_slots = true;
    /// Under blame_targeted_slots: whether a realizable parent's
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
    bool direction_gated = false;
    /// FRETISH only, under direction_gated: a realizable parent's
    /// timing step on a `within n` or `for n` chain moves to the chain's
    /// midpoint rather than to the original's value. Costs no draw.
    bool bisect_steps = false;
    /// FRETISH only, under direction_gated: how a realizable parent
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
    /// or weight (removing a guarantee, moving a timing off Always or
    /// Eventually, and the jumps of a tick-count step) is multiplied by
    /// `1 + step_scaling * (1 - 2 * status)`, so a parent far from realizable
    /// takes more of them and one near it fewer. A crossover offspring or a
    /// parent without a status is unscaled. At 0 nothing is read and the
    /// stream is the one before it existed.
    double step_scaling = 0.0;
};
