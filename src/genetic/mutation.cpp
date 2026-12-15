#include "genetic/mutation.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "config.hpp"
#include "fitness/status.hpp"
#include "genetic/binary_kind.hpp"
#include "genetic/diversity.hpp"
#include "genetic/monotone.hpp"
#include "genetic/order_moves.hpp"
#include "genetic/ordered_language.hpp"
#include "prop_formula.hpp"
#include "psp/mutation.hpp"
#include "psp/ordered_language.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"

namespace {

std::string random_atom(const std::vector<std::string>& atoms,
                        const RandomSource& random_source) {
    assert(!atoms.empty());
    return atoms[random_source.next_index(atoms.size())];
}

std::string mutate_atom_name(const std::string& atom,
                             const std::vector<std::string>& atoms,
                             const RandomSource& random_source) {
    if (atom == "true") {
        return "false";
    }
    if (atom == "false") {
        return "true";
    }
    if (atoms.empty()) {
        return atom;
    }
    const std::size_t index = random_source.next_index(atoms.size());
    // Prefer a distinct atom, as the TLSF path's flip_or_replace_atom does.
    // Without this a rename is a no-op one time in the pool size, which on a
    // two-signal specification is every other draw. The step past costs no
    // draw.
    for (std::size_t step = 0; step < atoms.size(); ++step) {
        const std::string& name = atoms[(index + step) % atoms.size()];
        if (name != atom) {
            return name;
        }
    }
    return atom;
}

// Whether @p atoms holds a name other than @p atom, so that a rename changes
// the atom. A boolean constant always renames, to the other constant.
bool can_rename(const std::string& atom,
                const std::vector<std::string>& atoms) {
    if (atom == "true" || atom == "false") {
        return true;
    }
    return std::any_of(
        atoms.begin(), atoms.end(),
        [&atom](const std::string& name) { return name != atom; });
}

// Rename the atom, negate it, or graft a drawn anchor onto it under a fresh
// connective. The graft case is what lets a weakening guard a *positive*
// literal in one draw. Before it, the only rule that grew a formula in place
// was mutate_not_subtree's, which fires at a Not node alone, so guarding a
// negated literal cost one draw and guarding a positive one cost three
// (rename, negate, graft) through intermediates that had to survive selection
// to reach the third. experiments/2026-08-14-aurus-h2h/REPORT.md §1 measures
// the consequence: minepump's ideals guard a positive antecedent, and PEREDUR
// reached one in 1 of 20 seeds while AuRUS, whose add-disjunct rule has no
// such gate, reached it in 30 of 30.
//
// Every move changes the atom. A rename is offered only where the pool holds
// another name, and the graft only where the pool holds an anchor.
Formula mutate_atom_formula(const Formula& formula,
                            const std::vector<std::string>& atoms,
                            const RandomSource& random_source) {
    const std::optional<std::string> atom = formula.atom_name();
    if (!atom.has_value()) {
        assert(false);
        __builtin_unreachable();
    }
    enum class Move : std::uint8_t { Rename, Negate, Graft };
    std::vector<Move> moves;
    if (can_rename(*atom, atoms)) {
        moves.push_back(Move::Rename);
    }
    moves.push_back(Move::Negate);
    if (!atoms.empty()) {
        moves.push_back(Move::Graft);
    }
    switch (moves[random_source.next_index(moves.size())]) {
        case Move::Rename:
            return Formula::make_atom(
                mutate_atom_name(*atom, atoms, random_source));
        case Move::Negate:
            return Formula::make_unary(Formula::Kind::Not, formula);
        case Move::Graft: {
            // Sequenced into locals: each call draws, and the evaluation order
            // of a call's arguments is unspecified. The anchor's polarity is
            // drawn as well: a guard is as often negative as positive, and
            // minepump's ideal wants `high_water & !methane` from an atom
            // `high_water`, which a positive-only anchor cannot reach without
            // a second mutation.
            const Formula atom_formula =
                Formula::make_atom(random_atom(atoms, random_source));
            const bool negate_anchor = random_source.next_bool();
            const Formula anchor =
                negate_anchor
                    ? Formula::make_unary(Formula::Kind::Not, atom_formula)
                    : atom_formula;
            const Formula::Kind kind = pick_binary_kind(random_source);
            const bool anchor_first = random_source.next_bool();
            return anchor_first ? Formula::make_binary(kind, anchor, formula)
                                : Formula::make_binary(kind, formula, anchor);
        }
    }
    assert(false);
    __builtin_unreachable();
}

// At `!child`: strip the negation, or, where the pool holds an anchor, join
// one to the negation under a drawn connective. Both change the node.
Formula mutate_not_subtree(const Formula& child,
                           const std::vector<std::string>& atoms,
                           const RandomSource& random_source) {
    if (atoms.empty() || random_source.next_bool()) {
        return child;
    }
    const Formula anchor =
        Formula::make_atom(random_atom(atoms, random_source));
    const Formula::Kind kind = pick_binary_kind(random_source);
    return Formula::make_binary(kind, anchor,
                                Formula::make_unary(Formula::Kind::Not, child));
}

// A connective drawn uniformly from pick_binary_kind's four other than
// @p kind. One draw.
Formula::Kind pick_other_binary_kind(Formula::Kind kind,
                                     const RandomSource& random_source) {
    constexpr std::array<Formula::Kind, 4> k_kinds = {
        Formula::Kind::And, Formula::Kind::Or, Formula::Kind::Implies,
        Formula::Kind::Iff};
    std::vector<Formula::Kind> others;
    for (const Formula::Kind other : k_kinds) {
        if (other != kind) {
            others.push_back(other);
        }
    }
    return others[random_source.next_index(others.size())];
}

// At `left op right`: keep one operand, or rebuild the node, either negated
// under any connective or unnegated under a connective other than op. Each
// changes the node.
Formula mutate_binary_subtree(Formula::Kind kind,
                              const std::pair<Formula, Formula>& children,
                              const RandomSource& random_source) {
    if (!random_source.next_bool()) {
        return random_source.next_bool() ? children.first : children.second;
    }
    if (random_source.next_bool()) {
        return Formula::make_unary(
            Formula::Kind::Not,
            Formula::make_binary(pick_binary_kind(random_source),
                                 children.first, children.second));
    }
    return Formula::make_binary(pick_other_binary_kind(kind, random_source),
                                children.first, children.second);
}

bool is_temporal_kind(Formula::Kind kind) {
    switch (kind) {
        case Formula::Kind::Next:
        case Formula::Kind::Eventually:
        case Formula::Kind::Globally:
        case Formula::Kind::Until:
        case Formula::Kind::Release:
        case Formula::Kind::WeakUntil:
            return true;
        case Formula::Kind::Atom:
        case Formula::Kind::Not:
        case Formula::Kind::And:
        case Formula::Kind::Or:
        case Formula::Kind::Implies:
        case Formula::Kind::Iff:
            return false;
    }
    assert(false);
    __builtin_unreachable();
}

}  // namespace

Formula draw_literal(const std::vector<std::string>& pool,
                     const RandomSource& random_source) {
    const Formula atom =
        Formula::make_atom(pool[random_source.next_index(pool.size())]);
    return random_source.next_bool()
               ? Formula::make_unary(Formula::Kind::Not, atom)
               : atom;
}

// One site, drawn uniformly over the formula's non-temporal nodes, as
// crossover's graft_at_uniform_site draws over every node, and that node's
// rule. FRETISH formulae are propositional; the TLSF path calls this only on
// propositional subtrees, and a temporal node is never a site. Every rule
// changes its node, so the formula changes.
Formula mutate_formula(const Formula& formula,
                       const std::vector<std::string>& atoms,
                       const RandomSource& random_source) {
    assert(random_source);
    std::size_t n_sites = 0;
    formula.visit_post_order(
        [&n_sites](Formula::Kind kind, const std::string*) {
            if (!is_temporal_kind(kind)) {
                ++n_sites;
            }
        });
    // Every leaf is an atom, so a formula has a site.
    assert(n_sites > 0);
    const std::size_t site = random_source.next_index(n_sites);
    std::size_t visited = 0;
    // Views, not copies: only the drawn site's subtree is copied.
    auto mutated = formula.rewrite_subtrees(
        [&](const Formula::Subtree& subtree) -> std::optional<Formula> {
            if (is_temporal_kind(subtree.kind()) || visited++ != site) {
                return std::nullopt;
            }
            switch (subtree.kind()) {
                case Formula::Kind::Atom:
                    return mutate_atom_formula(subtree.formula(), atoms,
                                               random_source);
                case Formula::Kind::Not:
                    return mutate_not_subtree(subtree.child().formula(), atoms,
                                              random_source);
                default:
                    return mutate_binary_subtree(
                        subtree.kind(),
                        {subtree.left().formula(), subtree.right().formula()},
                        random_source);
            }
        });
    mutated.remove_double_negation();
    return mutated;
}

namespace {

// The share of a scaled draw that a large move takes: its unscaled share
// @p base times @p scale, capped at 1.
double scaled_share(double base, double scale) {
    return std::min(1.0, base * scale);
}

// Under a step scale, whether a tick-count step takes one of its large
// options, which hold the share @p base of the unscaled draw, rather than its
// single edge. One next_real, so at a scale of 1 the two choices keep the
// shares they have unscaled.
bool draws_large(double base, double scale, const RandomSource& random_source) {
    const bool large = random_source.next_real() < scaled_share(base, scale);
    if (large) {
        StepScalingStats::n_large++;
    } else {
        StepScalingStats::n_small++;
    }
    return large;
}

constexpr double k_half = 0.5;
constexpr double k_two_thirds = 2.0 / 3.0;

// A grown tick count, held at timing::k_max_ticks. The step is drawn first and
// then clamped, so a count at the cap takes the same draws as one below it.
std::size_t grown_ticks(std::size_t ticks) {
    return std::min(ticks, timing::k_max_ticks);
}

Timing weaken_for_timing(const timing::ForTicks& for_ticks,
                         const RandomSource& random_source, StepScale scale) {
    if (for_ticks.m_ticks == 1) {
        return random_source.next_bool() ? timing::next_timepoint()
                                         : timing::immediately();
    }
    if (scale.m_factor.has_value()) {
        return draws_large(k_half, *scale.m_factor, random_source)
                   ? timing::for_ticks(for_ticks.m_ticks / 2)
                   : timing::for_ticks(for_ticks.m_ticks - 1);
    }
    const bool single = random_source.next_bool();
    scale.tally(!single);
    return single ? timing::for_ticks(for_ticks.m_ticks - 1)
                  : timing::for_ticks(for_ticks.m_ticks / 2);
}

Timing weaken_within_timing(const timing::WithinTicks& within_ticks,
                            const RandomSource& random_source,
                            StepScale scale) {
    if (scale.m_factor.has_value()) {
        if (!draws_large(k_two_thirds, *scale.m_factor, random_source)) {
            return timing::within_ticks(grown_ticks(within_ticks.m_ticks + 1));
        }
        return random_source.next_bool()
                   ? timing::within_ticks(grown_ticks(within_ticks.m_ticks * 2))
                   : timing::eventually();
    }
    const std::size_t index = random_source.next_index(3);
    scale.tally(index != 0);
    switch (index) {
        case 0:
            return timing::within_ticks(grown_ticks(within_ticks.m_ticks + 1));
        case 1:
            return timing::within_ticks(grown_ticks(within_ticks.m_ticks * 2));
        case 2:
            return timing::eventually();
        default:
            assert(false);
            __builtin_unreachable();
    }
}

Timing strengthen_for_timing(const timing::ForTicks& for_ticks,
                             const RandomSource& random_source,
                             StepScale scale) {
    if (scale.m_factor.has_value()) {
        if (!draws_large(k_two_thirds, *scale.m_factor, random_source)) {
            return timing::for_ticks(grown_ticks(for_ticks.m_ticks + 1));
        }
        return random_source.next_bool()
                   ? timing::for_ticks(grown_ticks(for_ticks.m_ticks * 2))
                   : timing::always();
    }
    const std::size_t index = random_source.next_index(3);
    scale.tally(index != 0);
    switch (index) {
        case 0:
            return timing::for_ticks(grown_ticks(for_ticks.m_ticks + 1));
        case 1:
            return timing::for_ticks(grown_ticks(for_ticks.m_ticks * 2));
        case 2:
            return timing::always();
        default:
            assert(false);
            __builtin_unreachable();
    }
}

Timing strengthen_within_timing(const timing::WithinTicks& within_ticks,
                                const RandomSource& random_source,
                                StepScale scale) {
    if (within_ticks.m_ticks == 1) {
        return random_source.next_bool() ? timing::next_timepoint()
                                         : timing::immediately();
    }
    // `after n-1` pins the response to one tick rather than stepping along the
    // `within` chain, so it counts with the halving as a large move.
    if (scale.m_factor.has_value()) {
        if (!draws_large(k_two_thirds, *scale.m_factor, random_source)) {
            return timing::within_ticks(within_ticks.m_ticks - 1);
        }
        return random_source.next_bool()
                   ? timing::within_ticks((within_ticks.m_ticks + 1) / 2)
                   : timing::after_ticks(within_ticks.m_ticks - 1);
    }
    const std::size_t index = random_source.next_index(3);
    scale.tally(index != 0);
    switch (index) {
        case 0:
            return timing::within_ticks(within_ticks.m_ticks - 1);
        case 1:
            // Halve rounding up, so the result stays >= 1 and strictly below
            // m_ticks for every m_ticks > 1.
            return timing::within_ticks((within_ticks.m_ticks + 1) / 2);
        case 2:
            return timing::after_ticks(within_ticks.m_ticks - 1);
        default:
            assert(false);
            __builtin_unreachable();
    }
}

// Timing is an alias for a std::variant, so ADL from inside <algorithm> finds
// only std's element-wise variant comparisons, not requirement.hpp's
// namespace-scope ones. Naming them in a lambda picks up the right overloads.
void sort_unique_timings(std::vector<Timing>& timings) {
    std::sort(timings.begin(), timings.end(),
              [](const Timing& lhs, const Timing& rhs) { return lhs < rhs; });
    timings.erase(std::unique(timings.begin(), timings.end(),
                              [](const Timing& lhs, const Timing& rhs) {
                                  return lhs == rhs;
                              }),
                  timings.end());
}

// The timings a donor pool lends to the two extremes of the order, derived from
// the timings the specification already uses. Always and Eventually take the
// same set from opposite sides: everything here is strictly below Always and
// strictly above Eventually, so it strengthens the one and weakens the other.
// A quantified donor lends only its tick count, spent as `for n ticks`, never
// its own kind — `within n` would be a second spelling of one count, and
// `after n` is not comparable to Always at all, forbidding the response at the
// ticks where Always demands it. Immediately and NextTimepoint lend themselves.
std::vector<Timing> donated_candidates(const std::vector<Timing>& timing_pool) {
    std::vector<Timing> candidates;
    for (const Timing& donor : timing_pool) {
        std::visit(
            [&candidates](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, timing::WithinTicks> ||
                              std::is_same_v<T, timing::ForTicks> ||
                              std::is_same_v<T, timing::AfterTicks>) {
                    // `for 0 ticks` is just Immediately spelled differently,
                    // and only AfterTicks can carry a zero count.
                    if (value.m_ticks > 0) {
                        candidates.push_back(timing::for_ticks(value.m_ticks));
                    }
                } else if constexpr (std::is_same_v<T, timing::Immediately>) {
                    candidates.push_back(timing::immediately());
                } else if constexpr (std::is_same_v<T, timing::NextTimepoint>) {
                    candidates.push_back(timing::next_timepoint());
                } else {
                    // The extremes themselves lend nothing. A stop timing lies
                    // below Always but not above Eventually, so it cannot join
                    // a set the two extremes share.
                    static_assert(std::is_same_v<T, timing::Eventually> ||
                                  std::is_same_v<T, timing::Always> ||
                                  timing::k_carries_stop<T>);
                }
            },
            donor);
    }
    sort_unique_timings(candidates);
    return candidates;
}

// The timings a donor pool lends to Always alone: `until s` for every stop a
// live Until or Before carries. Always implies `until s` whatever s is, so any
// stop is sound, but `until s` does not imply Eventually, so these stay out of
// the set donated_candidates shares between the two extremes. Until sorts after
// every other kind, so appending these keeps a stop-free pool's candidate list,
// and the index a draw lands on, exactly as it was.
std::vector<Timing> donated_to_always(const std::vector<Timing>& timing_pool) {
    std::vector<Timing> candidates = donated_candidates(timing_pool);
    std::vector<Timing> stops;
    for (const Timing& donor : timing_pool) {
        if (const Formula* stop = timing_stop(donor)) {
            stops.push_back(timing::until(*stop));
        }
    }
    sort_unique_timings(stops);
    candidates.insert(candidates.end(), stops.begin(), stops.end());
    return candidates;
}

// Moves an extreme of the order inwards, into one of the @p candidates its pool
// donates. With nothing to donate it returns @p extreme unchanged, and costs no
// draw, so a specification with no interior timing anywhere cannot acquire one.
Timing move_off_extreme(const Timing& extreme,
                        const std::vector<Timing>& candidates,
                        const RandomSource& random_source) {
    if (candidates.empty()) {
        return extreme;
    }
    return candidates[random_source.next_index(candidates.size())];
}

Timing strengthen_timing(const Timing& timing,
                         const std::vector<Timing>& timing_pool,
                         const RandomSource& random_source, StepScale scale) {
    const auto mutation_function = [&](const auto& value) -> Timing {
        using T = std::decay_t<decltype(value)>;
        // Always is the top of the order and has no strengthening. It is also
        // `until false`, the strongest stop, and the one kind above `until s`.
        constexpr bool strengthens_to_always =
            std::is_same_v<T, timing::Always> ||
            std::is_same_v<T, timing::Until>;
        if constexpr (std::is_same_v<T, timing::Immediately> ||
                      std::is_same_v<T, timing::NextTimepoint>) {
            return timing::for_ticks(1);
        } else if constexpr (strengthens_to_always) {
            return timing::always();
        } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
            return strengthen_for_timing(value, random_source, scale);
        } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
            // `after n` expands to ¬R at ticks 0..n ∧ R at tick n+1, pinning
            // the response to a single tick. Nothing in the timing order lies
            // strictly above it: `after n-1` and `always` both demand R at a
            // tick where `after n` demands ¬R, so they contradict rather than
            // strengthen it. AfterTicks therefore has no strengthening.
            return timing::after_ticks(value.m_ticks);
        } else if constexpr (std::is_same_v<T, timing::WithinTicks>) {
            return strengthen_within_timing(value, random_source, scale);
        } else if constexpr (std::is_same_v<T, timing::Eventually>) {
            return move_off_extreme(timing::eventually(),
                                    donated_candidates(timing_pool),
                                    random_source);
        } else if constexpr (std::is_same_v<T, timing::Before>) {
            // `before s` is incomparable with every other kind.
            return value;
        } else {
            static_assert(timing::k_unhandled_timing<T>);
        }
    };
    return std::visit(mutation_function, timing);
}

Timing weaken_timing(const Timing& timing,
                     const std::vector<Timing>& timing_pool,
                     const RandomSource& random_source, StepScale scale) {
    const auto mutation_function = [&](const auto& value) -> Timing {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, timing::Immediately> ||
                      std::is_same_v<T, timing::NextTimepoint>) {
            return timing::within_ticks(1);
        } else if constexpr (std::is_same_v<T, timing::Always>) {
            return move_off_extreme(timing::always(),
                                    donated_to_always(timing_pool),
                                    random_source);
        } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
            return weaken_for_timing(value, random_source, scale);
        } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
            // `within n` at the cap is not below `after n`, so a count at the
            // cap stays where it is.
            if (value.m_ticks >= timing::k_max_ticks) {
                return value;
            }
            return timing::within_ticks(value.m_ticks + 1);
        } else if constexpr (std::is_same_v<T, timing::WithinTicks>) {
            return weaken_within_timing(value, random_source, scale);
        } else if constexpr (std::is_same_v<T, timing::Eventually>) {
            return timing::eventually();
        } else if constexpr (timing::k_carries_stop<T>) {
            // No kind lies below `until s`, and `before s` is incomparable with
            // every kind, so both weaken only through their stop.
            return value;
        } else {
            static_assert(timing::k_unhandled_timing<T>);
        }
    };
    return std::visit(mutation_function, timing);
}

// --- Scope and condition type -------------------------------------------
//
// Both fields carry an implication order, so both can be mutated in a
// direction the way timings are, rather than redrawn freely and left to the
// filters. Every edge below was measured with `ltlfilt --implied-by` over the
// lowered formula; test_scope_order_is_pinned re-derives them, so a wrong entry
// fails the suite rather than surfacing later as a candidate that moved the
// wrong way.

// Continual implies Trigger for every scope and every timing: a trigger fires
// on the rising edges of its condition, which are a subset of the timepoints
// where the condition holds. So Continual is the strengthening and Trigger the
// weakening, and this order needs no table. The two coincide at `always` under
// the five plain scopes and at `eventually` under the three `only` ones, and
// are strictly ordered everywhere else.
// The order has two elements, so the direction alone names the target and the
// current value is not read: strengthening an already-Continual requirement
// leaves it where it is, exactly as strengthen_timing does at Always.
ConditionType mutate_condition_type(Direction direction) {
    return direction == Direction::Strengthen ? ConditionType::Continual
                                              : ConditionType::Trigger;
}

// A scope other than Global names a mode, so a move onto one is available only
// where the specification declares at least one.
Scope move_scope(const Scope& scope, Direction direction, const Timing& timing,
                 ConditionType condition_type,
                 const std::vector<std::string>& mode_pool,
                 const RandomSource& random_source) {
    std::vector<Scope> candidates;
    for (const ScopeEdge& edge : scope_edges(timing, condition_type)) {
        const ScopeKind from = direction == Direction::Strengthen
                                   ? edge.m_weaker
                                   : edge.m_stronger;
        const ScopeKind target = direction == Direction::Strengthen
                                     ? edge.m_stronger
                                     : edge.m_weaker;
        if (from != scope.m_kind) {
            continue;
        }
        if (target == ScopeKind::Global) {
            candidates.push_back(Scope{});
            continue;
        }
        if (!scope.is_global()) {
            // Every edge between two non-Global scopes holds one mode at a
            // time: `notin m` implies `before m`, and implies nothing about
            // `before m'`. The mode travels with the move, and the pool is not
            // consulted.
            candidates.push_back(Scope{target, scope.m_mode});
            continue;
        }
        // Global implies the scoped form for *every* mode, so any declared one
        // is a sound target.
        for (const std::string& mode : mode_pool) {
            candidates.push_back(Scope{target, mode});
        }
    }
    if (candidates.empty()) {
        return scope;
    }
    return candidates[random_source.next_index(candidates.size())];
}

// Which way a monotone rewrite of a field has to move for the requirement to
// move @p direction, given whether the field sits under a negation.
MonotoneDirection monotone_of(Direction direction, bool flipped) {
    return (direction == Direction::Weaken) != flipped
               ? MonotoneDirection::Weaken
               : MonotoneDirection::Strengthen;
}

// The direction a monotone rewrite of the response must take, or nothing where
// the response occurs at both polarities in the lowered requirement and no
// rewrite of it says anything about the whole.
//
// scope_wrap places its argument positively in every one of its eight
// branches, and both the continual wrapper `G(c -> body)` and the trigger's
// two conjuncts place `body` positively, so what is left to decide is the
// timing and the scope's polarity.
std::optional<MonotoneDirection> response_direction(
    const Requirement& requirement, Direction direction) {
    // expand_after builds `!r & X(!r & X(... & X(r)))` and the bounded form
    // conjoins `for n (!r)` with `within n+1 r`, so `after n ticks` holds its
    // response at both polarities either way.
    if (std::holds_alternative<timing::AfterTicks>(requirement.m_timing)) {
        return std::nullopt;
    }
    // An "only" scope carries the negation of the timing's obligation
    // (negated_timing_body), which puts the response under a Not.
    return monotone_of(direction, is_only_scope(requirement.m_scope.m_kind));
}

// The same for the condition. Continual lowers to `G(c -> body)`, an
// antecedent and so uniformly negative; a trigger's rising edge is
// `(!c & Xc)`, which holds the condition at both polarities at once, and its
// second conjunct `(c -> body)` at neither of those two consistently.
std::optional<MonotoneDirection> condition_direction(
    const Requirement& requirement, Direction direction) {
    if (requirement.m_condition_type != ConditionType::Continual) {
        return std::nullopt;
    }
    return monotone_of(direction, true);
}

// The same for a stop. It occurs positively in `until`'s body and negatively
// in `before`'s, and an "only" scope lowers the dual timing over the negated
// obligation, which swaps the two. Both condition wrappers place the body
// positively, so the condition type does not enter.
MonotoneDirection stop_direction(const Requirement& requirement,
                                 Direction direction) {
    const bool is_before =
        std::holds_alternative<timing::Before>(requirement.m_timing);
    return monotone_of(direction,
                       is_before != is_only_scope(requirement.m_scope.m_kind));
}

// @p timing with its stop replaced by @p stop, keeping its kind.
Timing with_stop(const Timing& timing, Formula stop) {
    assert(timing_stop(timing) != nullptr);
    if (std::holds_alternative<timing::Before>(timing)) {
        return timing::before(std::move(stop));
    }
    return timing::until(std::move(stop));
}

// The monotone arm, offered ahead of the general rewrite.
// cfg.mutation.p_monotone is read before the RandomSource is touched, so at 0
// the arm costs no draw and the breeding stream is what it was before it
// existed. @p free_rewrite, where given, is set when the rewrite is the general
// one, which has no direction.
Formula rewrite_field(const Formula& field,
                      const std::vector<std::string>& atoms,
                      std::optional<MonotoneDirection> direction,
                      const MutationConfig& cfg,
                      const RandomSource& random_source, bool* free_rewrite) {
    if (cfg.p_monotone > 0.0 && direction.has_value() && !atoms.empty() &&
        random_source.next_real() < cfg.p_monotone) {
        return monotone_rewrite(field, *direction, atoms, random_source);
    }
    if (free_rewrite != nullptr) {
        *free_rewrite = true;
    }
    return mutate_formula(field, atoms, random_source);
}

}  // namespace

std::vector<Timing> collect_timing_pool(const Specification& specification) {
    std::vector<Timing> pool;
    pool.reserve(specification.m_assumptions.size() +
                 specification.m_guarantees.size());
    // Removed requirements contribute no timings: the extremes draw from the
    // shapes the specification actually uses, and a deleted requirement's is
    // not one of them.
    const auto add = [&pool](const std::vector<Requirement>& reqs) {
        for (const Requirement& req : reqs) {
            // A fixed requirement's timing is an inert default, not a shape
            // the specification uses.
            if (req.m_removed || req.is_fixed()) {
                continue;
            }
            pool.push_back(req.m_timing);
        }
    };
    add(specification.m_assumptions);
    add(specification.m_guarantees);
    sort_unique_timings(pool);
    return pool;
}

namespace {

// True when the operator moving @p direction under @p scope goes through the
// Global order's strengthenings: the only scopes reverse the order, so there
// the opposite operator is the one moving in direction.
bool global_strengthen(Direction direction, ScopeKind scope) {
    return (direction == Direction::Strengthen) != is_only_scope(scope);
}

// mutate_timing under a step scale, which the tick-count steps read.
Timing mutate_timing_scaled(const Timing& timing, Direction direction,
                            ScopeKind scope,
                            const std::vector<Timing>& timing_pool,
                            const RandomSource& random_source,
                            StepScale scale) {
    assert(random_source);
    const bool strengthen = global_strengthen(direction, scope);
    const Timing moved =
        strengthen
            ? strengthen_timing(timing, timing_pool, random_source, scale)
            : weaken_timing(timing, timing_pool, random_source, scale);
    // The other scopes drop edges from the Global order, and a step along a
    // dropped edge is refused. Every step is an edge under Global and After,
    // so their moves, and the draws that pick them, are unchanged.
    const bool sound = direction == Direction::Strengthen
                           ? timing_implies(moved, timing, scope)
                           : timing_implies(timing, moved, scope);
    assert(sound || (scope != ScopeKind::Global && scope != ScopeKind::After));
    return sound ? moved : timing;
}

}  // namespace

Timing mutate_timing(const Timing& timing, Direction direction, ScopeKind scope,
                     const std::vector<Timing>& timing_pool,
                     const RandomSource& random_source) {
    return mutate_timing_scaled(timing, direction, scope, timing_pool,
                                random_source, StepScale{});
}

namespace {

// True when the timing arm moving @p requirement in @p direction moves it off
// Always or Eventually. Such a move has no single edge to take instead, since
// each extreme moves only into a donated timing, so under a step scale the
// arm's rate is what scales. Every other timing keeps cfg.mutation.p_timing and
// scales inside its tick-count step.
bool moves_off_extreme(const Requirement& requirement, Direction direction) {
    return global_strengthen(direction, requirement.m_scope.m_kind)
               ? std::holds_alternative<timing::Eventually>(
                     requirement.m_timing)
               : std::holds_alternative<timing::Always>(requirement.m_timing);
}

// The fields of a FRETISH requirement a mutation may draw, in the order of
// their weights.
enum class FretishField : std::uint8_t {
    Response,
    Trigger,
    Timing,
    Stop,
    ConditionType,
    Scope
};
constexpr std::size_t k_n_fretish_fields = 6;

}  // namespace

Requirement mutate_requirement_tracked(
    const Requirement& requirement, const std::vector<std::string>& atoms,
    const std::vector<std::string>& condition_atoms, Direction direction,
    const std::vector<Timing>& timing_pool,
    const std::vector<std::string>& mode_pool,
    const RandomSource& random_source, const MutationConfig& cfg,
    bool* free_rewrite, StepScale scale) {
    Requirement mutated = requirement;
    // A timing moving off Always or Eventually is a large move, so under a
    // step scale its weight scales.
    const bool off_extreme = moves_off_extreme(requirement, direction);
    const bool scaled_extreme = scale.m_factor.has_value() && off_extreme;
    const double timing_weight =
        scaled_extreme ? scaled_share(cfg.p_timing, *scale.m_factor)
                       : cfg.p_timing;
    const Formula* stop = timing_stop(requirement.m_timing);
    // One field, drawn by weight among the fields the requirement has. A
    // field at weight 0 is left out before the draw, and with every weight
    // at 0 nothing is drawn.
    const std::array<double, k_n_fretish_fields> weights = {
        cfg.p_response,       cfg.p_trigger,
        timing_weight,        stop != nullptr ? cfg.p_stop : 0.0,
        cfg.p_condition_type, cfg.p_scope};
    const std::optional<std::size_t> field =
        draw_weighted(weights, random_source);
    if (!field.has_value()) {
        return mutated;
    }
    switch (static_cast<FretishField>(*field)) {
        case FretishField::Response:
            mutated.m_response =
                rewrite_field(requirement.m_response, atoms,
                              response_direction(requirement, direction), cfg,
                              random_source, free_rewrite);
            break;
        case FretishField::Trigger:
            mutated.m_condition =
                rewrite_field(requirement.m_condition, condition_atoms,
                              condition_direction(requirement, direction), cfg,
                              random_source, free_rewrite);
            break;
        case FretishField::Timing:
            if (scaled_extreme) {
                StepScalingStats::n_large++;
            } else if (off_extreme) {
                scale.tally_large();
            }
            mutated.m_timing = mutate_timing_scaled(
                requirement.m_timing, direction, requirement.m_scope.m_kind,
                timing_pool, random_source, scale);
            break;
        case FretishField::Stop:
            mutated.m_timing =
                with_stop(requirement.m_timing,
                          rewrite_field(*stop, condition_atoms,
                                        stop_direction(requirement, direction),
                                        cfg, random_source, free_rewrite));
            break;
        case FretishField::ConditionType:
            mutated.m_condition_type = mutate_condition_type(direction);
            break;
        case FretishField::Scope:
            mutated.m_scope = move_scope(
                requirement.m_scope, direction, requirement.m_timing,
                requirement.m_condition_type, mode_pool, random_source);
            break;
    }
    mutated.m_ltl = requirement_to_ltl(mutated);
    return mutated;
}

Requirement mutate_requirement(const Requirement& requirement,
                               const std::vector<std::string>& atoms,
                               const std::vector<std::string>& condition_atoms,
                               Direction direction,
                               const std::vector<Timing>& timing_pool,
                               const std::vector<std::string>& mode_pool,
                               const RandomSource& random_source,
                               const MutationConfig& cfg) {
    return mutate_requirement_tracked(requirement, atoms, condition_atoms,
                                      direction, timing_pool, mode_pool,
                                      random_source, cfg, nullptr, StepScale{});
}

namespace {

// Appends @p offset plus the index of each requirement in @p reqs that is
// weakenable and not removed. Rewriting or removing a removed requirement
// spends the operator on content nothing reads.
template <typename Spec>
void append_live_weakenable(
    const std::vector<typename OrderedLanguage<Spec>::Requirement>& reqs,
    std::size_t offset, std::vector<std::size_t>& indices) {
    using Language = OrderedLanguage<Spec>;
    for (std::size_t i = 0; i < reqs.size(); ++i) {
        if (Language::is_weakenable(reqs[i]) && Language::is_live(reqs[i])) {
            indices.push_back(offset + i);
        }
    }
}

// Global indices (assumptions first, then guarantees) of requirements that may
// be mutated.
template <typename Spec>
std::vector<std::size_t> collect_weakenable_indices(const Spec& specification) {
    std::vector<std::size_t> indices;
    append_live_weakenable<Spec>(specification.m_assumptions, 0, indices);
    append_live_weakenable<Spec>(specification.m_guarantees,
                                 specification.m_assumptions.size(), indices);
    return indices;
}

// True if the requirement at @p idx is equal to any other requirement in the
// list, using the same ordering-based equality as the rest of the algorithm.
template <typename Req>
bool creates_duplicate(const std::vector<Req>& requirements, std::size_t idx) {
    for (std::size_t i = 0; i < requirements.size(); ++i) {
        if (i == idx) {
            continue;
        }
        const bool equal = !(requirements[i] < requirements[idx]) &&
                           !(requirements[idx] < requirements[i]);
        if (equal) {
            return true;
        }
    }
    return false;
}

// The atom pool a freshly added assumption draws its condition from: inputs
// plus outputs. Conditioning on system behaviour adds no obligation the system
// can dodge, so an output is safe in the condition. The response is drawn from
// the inputs alone (see add_assumption).
std::vector<std::string> assumption_condition_pool(
    const Specification& specification) {
    std::vector<std::string> pool = specification.m_in_atoms;
    pool.insert(pool.end(), specification.m_out_atoms.begin(),
                specification.m_out_atoms.end());
    return pool;
}

// Draws the condition of a freshly added assumption from @p pool. `true` stays
// in the draw so the unconditional GR(1) fairness assumption G F <atom> remains
// reachable — nothing else in the operator set can produce it, since
// mutate_atom_name rewrites a `true` condition to `false` rather than to an
// atom. The negation flip applies to atoms only: a negated `true` is `false`,
// and an assumption with a false condition constrains nothing.
Formula add_assumption_condition(const std::vector<std::string>& pool,
                                 const RandomSource& random_source,
                                 double p_conditional) {
    if (random_source.next_real() >= p_conditional) {
        return Formula("true");
    }
    Formula condition =
        Formula::make_atom(pool[random_source.next_index(pool.size())]);
    if (random_source.next_bool()) {
        condition = Formula::make_unary(Formula::Kind::Not, condition);
    }
    return condition;
}

// The timing of a conditional assumption's response, drawn uniformly from
// eventually, next and immediately, which lower to G(c -> F r), G(c -> X r)
// and G(c -> r) as tlsf_add_assumption's consequent modalities F, X and none
// do, and in the same order. One draw.
Timing draw_assumption_timing(const RandomSource& random_source) {
    switch (random_source.next_index(3)) {
        case 0:
            return timing::eventually();
        case 1:
            return timing::next_timepoint();
        default:
            return timing::immediately();
    }
}

// Builds a new environment assumption:
// `whenever <literal|true> C shall <timing> satisfy <input literal>`. An
// unconditional one is the fairness assumption G F r. A conditional one draws
// its timing from eventually, next and immediately: G(c -> F r), G(c -> X r)
// or G(c -> r). Each of condition and response is negated on a coin flip.
// Appending it strengthens the environment, which is how the algorithm
// repairs unrealizability that the rewrite-only operators cannot reach. It
// mirrors tlsf_add_assumption.
//
// The response is always an *input*, though the condition may be an output. An
// assumption that obliges an output is one the system can defeat by never
// raising its own signal, which discharges every guarantee at a stroke.
// Well-separation does not catch that in general: it rejects the unconditional
// `G F <output>`, but it passes the guarded `G(<lit> -> F <output>)`, because
// it asks whether the environment *can* satisfy the assumptions, and an
// environment that never raises the condition can. Drawing the response from
// the inputs closes the gap without a solver query. With no input there is
// nothing the environment alone can be obliged to do, so nothing is added.
//
// Condition and response are drawn independently from overlapping pools, so
// they can coincide, and `G(l -> F l)` and `G(l -> l)` are tautologies that
// constrain nothing. Flipping the condition's polarity in that case costs no
// draw and yields an assumption that says something. The flip applies under
// every timing, so that one rule covers all three.
Specification add_assumption(const Specification& specification,
                             const RandomSource& random_source,
                             const Config& cfg) {
    const std::vector<std::string>& inputs = specification.m_in_atoms;
    if (inputs.empty()) {
        return specification;
    }
    Formula response =
        Formula::make_atom(inputs[random_source.next_index(inputs.size())]);
    if (random_source.next_bool()) {
        response = Formula::make_unary(Formula::Kind::Not, response);
    }
    Formula condition = add_assumption_condition(
        assumption_condition_pool(specification), random_source,
        cfg.mutation.p_conditional_assumption);
    const Timing timing = condition == Formula("true")
                              ? timing::eventually()
                              : draw_assumption_timing(random_source);
    if (condition == response) {
        condition = Formula::make_unary(Formula::Kind::Not, condition);
        condition.remove_double_negation();
    }
    std::vector<Requirement> assumptions = specification.m_assumptions;
    assumptions.emplace_back(std::move(condition), std::move(response), timing,
                             ConditionType::Continual,
                             /*weakenable=*/true);
    return Specification(std::move(assumptions), specification.m_guarantees,
                         specification.m_in_atoms, specification.m_out_atoms,
                         specification.m_modes);
}

// The PSP mirror of add_assumption above, under the globally scope: the
// response pattern `whenever c holds, r eventually holds`, which lowers to
// the same G(c -> F r), or, for a conditional one, the universality pattern
// over `c -> r`, which lowers to G(c -> r). No PSP pattern lowers to
// G(c -> X r): bounded response at its least count, 1, gives
// G(c -> (r | X r)). So a conditional assumption draws its form from these
// two, where FRETISH and TLSF draw from three. The draws are otherwise those
// of the FRETISH operator, in the same order.
psp::Specification add_assumption(const psp::Specification& specification,
                                  const RandomSource& random_source,
                                  const Config& cfg) {
    const std::vector<std::string>& inputs = specification.m_in_atoms;
    if (inputs.empty()) {
        return specification;
    }
    Formula response =
        Formula::make_atom(inputs[random_source.next_index(inputs.size())]);
    if (random_source.next_bool()) {
        response = Formula::make_unary(Formula::Kind::Not, response);
    }
    std::vector<std::string> pool = specification.m_in_atoms;
    pool.insert(pool.end(), specification.m_out_atoms.begin(),
                specification.m_out_atoms.end());
    Formula condition = add_assumption_condition(
        pool, random_source, cfg.mutation.p_conditional_assumption);
    const bool immediate =
        !(condition == Formula("true")) && random_source.next_bool();
    if (condition == response) {
        condition = Formula::make_unary(Formula::Kind::Not, condition);
        condition.remove_double_negation();
    }
    std::vector<psp::Requirement> assumptions = specification.m_assumptions;
    if (immediate) {
        assumptions.emplace_back(
            psp::pattern::Universality{}, psp::PspScopeKind::Globally,
            std::nullopt,
            Formula::make_binary(Formula::Kind::Implies, std::move(condition),
                                 std::move(response)));
    } else {
        assumptions.emplace_back(psp::pattern::Response{},
                                 psp::PspScopeKind::Globally,
                                 std::move(condition), std::move(response));
    }
    return psp::Specification(
        std::move(assumptions), specification.m_guarantees,
        specification.m_in_atoms, specification.m_out_atoms);
}

// Guarantee slots that removal may take: weakenable, and not already removed.
template <typename Spec>
std::vector<std::size_t> removable_guarantee_indices(
    const Spec& specification) {
    std::vector<std::size_t> indices;
    append_live_weakenable<Spec>(specification.m_guarantees, 0, indices);
    return indices;
}

template <typename Spec>
std::size_t count_live_guarantees(const Spec& specification) {
    using Language = OrderedLanguage<Spec>;
    const auto& guarantees = Language::guarantees(specification);
    return static_cast<std::size_t>(
        std::count_if(guarantees.begin(), guarantees.end(),
                      [](const auto& req) { return Language::is_live(req); }));
}

// Deletes one guarantee by tombstoning it in place. The slot stays so that
// every comparison against the original keeps pairing the same requirements;
// erasing it would shift the rest and score unrelated pairs against each other.
// The mirror of add_assumption: that one strengthens the environment, this one
// weakens the system's obligations, and some repairs are only reachable by
// dropping a guarantee outright.
template <typename Spec>
Spec remove_guarantee(const Spec& specification,
                      const std::vector<std::size_t>& removable,
                      const RandomSource& random_source) {
    using Language = OrderedLanguage<Spec>;
    assert(!removable.empty());
    std::vector<typename Language::Requirement> guarantees =
        Language::guarantees(specification);
    const std::size_t choice =
        removable[random_source.next_index(removable.size())];
    guarantees[choice].m_removed = true;
    return Language::with_slots(specification,
                                Language::assumptions(specification),
                                std::move(guarantees));
}

// The structural actions, tried before any rewrite: the specification with an
// assumption added or a guarantee removed, or nothing where neither fired.
template <typename Spec>
std::optional<Spec> structural_action(const Spec& specification,
                                      const RandomSource& random_source,
                                      const Config& cfg, StepScale scale) {
    // Low-probability structural action: add a new environment assumption. The
    // Specification constructor deduplicates, so re-adding an existing
    // assumption is a harmless no-op. Available only when the specification
    // has an input, since the response of an added assumption must be one; a
    // spec without inputs spends no draw here and goes on to the rewrites.
    if (!specification.m_in_atoms.empty() &&
        random_source.next_real() < cfg.mutation.p_add_assumption) {
        return add_assumption(specification, random_source, cfg);
    }
    // The mirror action: delete a guarantee. Never the last live one, since a
    // specification with nothing left to guarantee is realizable by doing
    // nothing and is no repair at all. The probability is read before the draw
    // so that a zero costs no draw at all, which is what lets a config set it
    // to 0 and reproduce a run from before the operator existed.
    if (cfg.mutation.p_remove_guarantee > 0.0) {
        const std::vector<std::size_t> removable =
            removable_guarantee_indices(specification);
        // The floor is on live guarantees, not removable ones: removing the
        // only weakenable guarantee is fine while locked ones remain.
        // Removal is a large move, so a step scale scales its rate. The draw
        // against it is the same one either way.
        const double rate =
            scale.m_factor.has_value()
                ? scaled_share(cfg.mutation.p_remove_guarantee, *scale.m_factor)
                : cfg.mutation.p_remove_guarantee;
        if (!removable.empty() && count_live_guarantees(specification) > 1 &&
            random_source.next_real() < rate) {
            if (scale.m_factor.has_value()) {
                StepScalingStats::n_large++;
            }
            scale.tally_large();
            return remove_guarantee(specification, removable, random_source);
        }
    }
    return std::nullopt;
}

// Which way MutationConfig::direction_gated lets a mutation move the whole
// specification, read from what breeding knows about the parent.
enum class Gate : std::uint8_t {
    // No gate: the key is off, or there is no context or status.
    None,
    // An unrealizable parent: weaker, equal or sideways.
    Weaken,
    // A realizable parent: stronger, equal or sideways.
    Strengthen,
};

template <typename Spec>
Gate gate_of(const Config& cfg, const ParentContextT<Spec>* parent) {
    if (!cfg.mutation.direction_gated || parent == nullptr ||
        !parent->status.has_value()) {
        return Gate::None;
    }
    return parent->realizable ? Gate::Strengthen : Gate::Weaken;
}

// True when @p child, a free rewrite of @p parent, may stand under @p gate.
// A result proved to move the forbidden way is refused. One the rules cannot
// order either way is kept. Nothing here draws.
template <typename Spec>
bool admitted_by_gate(Gate gate, const Spec& parent, const Spec& child) {
    const MoveOrder order = OrderedLanguage<Spec>::classify_move(parent, child);
    const MoveOrder forbidden =
        gate == Gate::Weaken ? MoveOrder::Stronger : MoveOrder::Weaker;
    if (order == forbidden) {
        DirectionGateStats::n_forbidden++;
        return false;
    }
    return true;
}

// The step scale MutationConfig::step_scaling sets from @p parent's status:
// `1 + k * (1 - 2 * status)`, above 1 for a parent more than half way from
// realizable and below it nearer. A parent without a status is unscaled. With
// the key at 0 a mutation it would otherwise scale is tallied instead. Nothing
// here draws, so at 0 the stream is the unscaled one.
template <typename Spec>
StepScale step_scale(const Config& cfg, const ParentContextT<Spec>* parent) {
    if (parent == nullptr || !parent->status.has_value()) {
        return {};
    }
    if (cfg.mutation.step_scaling <= 0.0) {
        StepScalingStats::n_unscaled++;
        return {std::nullopt, true};
    }
    StepScalingStats::n_scaled++;
    const double status = std::clamp(*parent->status, 0.0, 1.0);
    return {1.0 + (cfg.mutation.step_scaling * (1.0 - (2.0 * status))), false};
}

// A realizable parent's steps back towards its original, each marked where
// MutationConfig::bisect_steps moved it to the midpoint of its timing chain.
template <typename Spec>
struct BackSteps {
    std::vector<typename OrderedLanguage<Spec>::Step> m_steps;
    std::vector<bool> m_bisected;
};

// Moves a step from @p current to the midpoint of the chain it crosses (on
// FRETISH, a `within n` or `for n` timing chain), rounding towards the
// destination, and returns whether it moved. A chain with no intermediate
// entry, or a midpoint that would merge two entries, leaves the step going all
// the way.
template <typename Spec>
bool bisect_step(const Spec& current,
                 typename OrderedLanguage<Spec>::Step& step) {
    using Language = OrderedLanguage<Spec>;
    const std::vector<typename Language::ChainValue> chain =
        Language::step_chain(current, step);
    if (chain.size() < 2) {
        return false;
    }
    std::optional<Spec> midpoint = Language::with_slot_value(
        current, step.m_side, step.m_slot, chain[(chain.size() - 1) / 2]);
    if (!midpoint.has_value()) {
        return false;
    }
    step.m_result = std::move(*midpoint);
    return true;
}

// The steps a realizable parent may take back towards its original, or none
// where it lent no original. Bisection replaces a step's result and draws
// nothing, so the list keeps its length.
template <typename Spec>
BackSteps<Spec> steps_back(const Spec& specification,
                           const ParentContextT<Spec>* parent,
                           const Config& cfg) {
    BackSteps<Spec> back;
    if (parent == nullptr || parent->original == nullptr) {
        return back;
    }
    back.m_steps =
        OrderedLanguage<Spec>::steps_towards(specification, *parent->original);
    back.m_bisected.assign(back.m_steps.size(), false);
    if (cfg.mutation.bisect_steps) {
        for (std::size_t i = 0; i < back.m_steps.size(); ++i) {
            back.m_bisected[i] = bisect_step(specification, back.m_steps[i]);
        }
    }
    return back;
}

// A position among @p n_steps steps followed by @p slots, global slot
// indices of @p specification: one next_index over them all, or under
// MutationConfig::slot_coverage, where @p parent lends coverage counts and the
// slot weights 1 / (1 + c) are unequal, one next_real over the weights instead.
// The slot weights are scaled to sum to the number of slots, so the steps
// keep their share of the draw and only the choice among the slots moves.
template <typename Spec>
std::size_t draw_position(std::size_t n_steps,
                          const std::vector<std::size_t>& slots,
                          const Spec& specification,
                          const ParentContextT<Spec>* parent,
                          const RandomSource& random_source) {
    const std::size_t total = n_steps + slots.size();
    if (parent == nullptr || parent->coverage == nullptr || slots.empty()) {
        return random_source.next_index(total);
    }
    SlotCoverageStats::n_draws++;
    const std::size_t n_assumptions =
        OrderedLanguage<Spec>::assumptions(specification).size();
    std::vector<double> weights(slots.size());
    double slot_mass = 0.0;
    bool equal = true;
    for (std::size_t k = 0; k < slots.size(); ++k) {
        const std::size_t count =
            coverage_of(*parent->coverage, slots[k], n_assumptions);
        weights[k] = 1.0 / (1.0 + static_cast<double>(count));
        slot_mass += weights[k];
        equal = equal && weights[k] == weights[0];
    }
    if (equal) {
        return random_source.next_index(total);
    }
    SlotCoverageStats::n_weighted++;
    const double scale = static_cast<double>(slots.size()) / slot_mass;
    double remaining = random_source.next_real() * static_cast<double>(total);
    if (remaining < static_cast<double>(n_steps)) {
        return static_cast<std::size_t>(remaining);
    }
    remaining -= static_cast<double>(n_steps);
    for (std::size_t k = 0; k < slots.size(); ++k) {
        remaining -= weights[k] * scale;
        if (remaining < 0.0) {
            return n_steps + k;
        }
    }
    return total - 1;
}

// Under MutationConfig::flip_tabu without MutationConfig::flip_sideways, drops
// from @p slots the slots @p parent's lineage holds tabu, unless that would
// leave none. Draws nothing.
template <typename Spec>
void skip_flipped(const ParentContextT<Spec>* parent, const Config& cfg,
                  std::vector<std::size_t>* slots) {
    if (cfg.mutation.flip_tabu == 0 || cfg.mutation.flip_sideways ||
        parent == nullptr || parent->flipped_slots.empty()) {
        return;
    }
    std::vector<std::size_t> allowed;
    for (const std::size_t idx : *slots) {
        if (!std::binary_search(parent->flipped_slots.begin(),
                                parent->flipped_slots.end(), idx)) {
            allowed.push_back(idx);
        }
    }
    if (allowed.size() == slots->size()) {
        return;
    }
    if (allowed.empty()) {
        FlipLineageStats::n_fallbacks++;
        return;
    }
    FlipLineageStats::n_skipped++;
    *slots = std::move(allowed);
}

// True where MutationConfig::flip_sideways rewrites slot @p idx sideways.
template <typename Spec>
bool sideways_slot(const ParentContextT<Spec>* parent, const Config& cfg,
                   std::size_t idx) {
    return cfg.mutation.flip_tabu > 0 && cfg.mutation.flip_sideways &&
           parent != nullptr &&
           std::binary_search(parent->flipped_slots.begin(),
                              parent->flipped_slots.end(), idx);
}

// Sets @p flag to @p value where the caller asked for it.
void report(bool* flag, bool value) {
    if (flag != nullptr) {
        *flag = value;
    }
}

// Takes step @p choice of @p back, counting it and reporting it through
// @p stepped.
template <typename Spec>
Spec take_step(BackSteps<Spec>& back, std::size_t choice, bool* stepped) {
    DirectionGateStats::n_steps++;
    report(stepped, true);
    if (back.m_bisected[choice]) {
        DirectionGateStats::n_bisected++;
    }
    return std::move(back.m_steps[choice].m_result);
}

// Whether a sideways rewrite @p child of @p parent stands: the rule must find
// the two incomparable. Counts the rewrite and, where it stands, the keep.
template <typename Spec>
bool sideways_kept(const Spec& parent, const Spec& child) {
    FlipLineageStats::n_sideways++;
    if (OrderedLanguage<Spec>::classify_move(parent, child) !=
        MoveOrder::Incomparable) {
        return false;
    }
    FlipLineageStats::n_sideways_kept++;
    return true;
}

// GateRealizable::Exchange for a realizable parent: one of @p back's steps
// towards @p original, then one weakening of a live weakenable slot still
// equal to the original's, which no edit has touched. Either half runs alone
// where the other has nothing to act on. The step moves only a slot that
// differs from the original, a tombstone or an appended assumption, so the
// slot the weakening picks is still in place after it. The step is proved
// stronger by construction; a free rewrite in the weakening is sorted against
// the stepped specification as an unrealizable parent's would be, and where
// it is refused the step stands alone.
template <typename Spec>
Spec exchange(const Spec& specification, BackSteps<Spec>& back,
              const std::vector<std::size_t>& weakenable, const Spec& original,
              const typename OrderedLanguage<Spec>::MutationPools& pools,
              const RandomSource& random_source, const Config& cfg,
              StepScale scale, bool* stepped,
              const ParentContextT<Spec>* parent) {
    using Language = OrderedLanguage<Spec>;
    using Req = typename Language::Requirement;
    const std::size_t n_assumptions =
        Language::assumptions(specification).size();
    std::vector<std::size_t> untouched;
    for (const std::size_t idx : weakenable) {
        const bool is_assumption = idx < n_assumptions;
        const std::size_t local = is_assumption ? idx : idx - n_assumptions;
        const std::vector<Req>& own = is_assumption
                                          ? Language::assumptions(specification)
                                          : Language::guarantees(specification);
        const std::vector<Req>& theirs = is_assumption
                                             ? Language::assumptions(original)
                                             : Language::guarantees(original);
        if (local < theirs.size() && own[local] == theirs[local]) {
            untouched.push_back(idx);
        }
    }
    skip_flipped(parent, cfg, &untouched);
    MutationStats::n_slot_draws++;
    Spec current = specification;
    if (!back.m_steps.empty()) {
        const std::size_t choice =
            random_source.next_index(back.m_steps.size());
        current = take_step(back, choice, stepped);
    }
    if (untouched.empty() || !Language::can_rewrite(pools)) {
        return current;
    }
    const std::size_t idx = untouched[draw_position(0, untouched, specification,
                                                    parent, random_source)];
    const bool is_assumption = idx < n_assumptions;
    const std::size_t local = is_assumption ? idx : idx - n_assumptions;
    std::vector<Req> assumptions = Language::assumptions(current);
    std::vector<Req> guarantees = Language::guarantees(current);
    std::vector<Req>& target = is_assumption ? assumptions : guarantees;
    assert(local < target.size());
    // Weakening the specification strengthens an assumption.
    const Direction direction =
        is_assumption ? Direction::Strengthen : Direction::Weaken;
    bool free_rewrite = false;
    const bool sideways = sideways_slot(parent, cfg, idx);
    target[local] = Language::mutate_slot(
        target[local], current, pools, direction, random_source,
        sideways ? Language::free_rewrite_rates(cfg) : cfg, &free_rewrite,
        scale);
    if (creates_duplicate(target, local)) {
        return current;
    }
    Spec weakened = Language::with_slots(current, std::move(assumptions),
                                         std::move(guarantees));
    if (sideways && !sideways_kept(current, weakened)) {
        return current;
    }
    if (free_rewrite && !admitted_by_gate(Gate::Weaken, current, weakened)) {
        return current;
    }
    return weakened;
}

}  // namespace

template <typename Spec>
std::vector<std::size_t> targeted_mutation_slots(
    const Spec& specification, const std::vector<std::size_t>& weakenable,
    const ParentContextT<Spec>& parent, const MutationConfig& cfg) {
    using Language = OrderedLanguage<Spec>;
    using Req = typename Language::Requirement;
    if (!parent.status.has_value()) {
        return {};
    }
    const std::size_t n_assumptions =
        Language::assumptions(specification).size();
    std::vector<std::size_t> targeted;
    if (!parent.realizable) {
        // An empty refused set on an unrealizable parent means the walk never
        // graded it, so it says nothing about where the conflict lies.
        if (parent.refused_guarantees.empty()) {
            return {};
        }
        for (const std::size_t idx : weakenable) {
            if (idx < n_assumptions ||
                std::binary_search(parent.refused_guarantees.begin(),
                                   parent.refused_guarantees.end(),
                                   idx - n_assumptions)) {
                targeted.push_back(idx);
            }
        }
        return targeted;
    }
    if (!cfg.blame_realizable || parent.original == nullptr) {
        return {};
    }
    const Spec& original = *parent.original;
    for (const std::size_t idx : weakenable) {
        const bool is_assumption = idx < n_assumptions;
        const std::size_t local = is_assumption ? idx : idx - n_assumptions;
        const std::vector<Req>& own = is_assumption
                                          ? Language::assumptions(specification)
                                          : Language::guarantees(specification);
        const std::vector<Req>& theirs = is_assumption
                                             ? Language::assumptions(original)
                                             : Language::guarantees(original);
        if (local >= theirs.size() || !(own[local] == theirs[local])) {
            targeted.push_back(idx);
        }
    }
    return targeted;
}

template std::vector<std::size_t> targeted_mutation_slots(
    const Specification&, const std::vector<std::size_t>&, const ParentContext&,
    const MutationConfig&);
template std::vector<std::size_t> targeted_mutation_slots(
    const psp::Specification&, const std::vector<std::size_t>&,
    const ParentContextT<psp::Specification>&, const MutationConfig&);

namespace {

// Under blame_targeted_slots, replaces @p weakenable with the slots
// targeted_mutation_slots aims at, where it aims at any. Draws nothing.
template <typename Spec>
void narrow_by_blame(const Spec& specification,
                     const ParentContextT<Spec>* parent, const Config& cfg,
                     std::vector<std::size_t>* weakenable) {
    if (!cfg.mutation.blame_targeted_slots || parent == nullptr) {
        return;
    }
    std::vector<std::size_t> targeted = targeted_mutation_slots(
        specification, *weakenable, *parent, cfg.mutation);
    if (targeted.empty()) {
        return;
    }
    if (targeted.size() < weakenable->size()) {
        SlotTargetingStats::n_targeted++;
    }
    *weakenable = std::move(targeted);
}

}  // namespace

namespace {

// The whole-specification mutation of every language with an OrderedLanguage:
// a structural action, two-way mutation, blame narrowing and one slot
// rewrite. FRETISH and PSP each instantiate it.
template <typename Spec>
Spec mutate_specification_impl(const Spec& specification,
                               const RandomSource& random_source,
                               const Config& cfg,
                               const ParentContextT<Spec>* parent,
                               bool* stepped) {
    using Language = OrderedLanguage<Spec>;
    using Req = typename Language::Requirement;
    assert(random_source);
    MutationStats::n_mutations++;
    report(stepped, false);
    const std::size_t n_assumptions =
        Language::assumptions(specification).size();
    assert(n_assumptions + Language::guarantees(specification).size() > 0);
    const Gate gate = gate_of(cfg, parent);
    const StepScale scale = step_scale(cfg, parent);
    // Both structural actions weaken the specification, so a realizable parent
    // under the gate skips them before their draws.
    const bool strengthening = gate == Gate::Strengthen;
    std::optional<Spec> acted =
        strengthening
            ? std::nullopt
            : structural_action(specification, random_source, cfg, scale);
    if (acted.has_value()) {
        return std::move(*acted);
    }
    const typename Language::PoolData pool_data =
        Language::pool_data(specification);
    const typename Language::MutationPools pools =
        Language::pools_of(pool_data);
    std::vector<std::size_t> weakenable_indices =
        collect_weakenable_indices(specification);
    // How a realizable parent strengthens; Towards for every other parent, so
    // the key is read only under the gate.
    const GateRealizable mode =
        strengthening ? cfg.mutation.gate_realizable : GateRealizable::Towards;
    // A realizable parent's strengthenings, each proved by classify_move and
    // moving one field, tombstone or appended assumption back towards the
    // original. Empty without the gate, and under Free, which takes none.
    BackSteps<Spec> back = strengthening && mode != GateRealizable::Free
                               ? steps_back(specification, parent, cfg)
                               : BackSteps<Spec>{};
    const std::vector<typename Language::Step>& steps = back.m_steps;
    if (weakenable_indices.empty() && steps.empty()) {
        return specification;
    }
    if (mode == GateRealizable::Exchange && parent->original != nullptr) {
        return exchange(specification, back, weakenable_indices,
                        *parent->original, pools, random_source, cfg, scale,
                        stepped, parent);
    }
    narrow_by_blame(specification, parent, cfg, &weakenable_indices);
    skip_flipped(parent, cfg, &weakenable_indices);
    // Under the gate a realizable parent draws once over its steps and its
    // rewritable slots together, each counted once, so a parent far from the
    // original mostly steps back and one at it mostly rewrites sideways.
    // Without the gate `steps` is empty and this is the slot draw alone.
    MutationStats::n_slot_draws++;
    const std::size_t choice = draw_position(
        steps.size(), weakenable_indices, specification, parent, random_source);
    if (choice < steps.size()) {
        return take_step(back, choice, stepped);
    }
    const std::size_t idx = weakenable_indices[choice - steps.size()];
    std::vector<Req> assumptions = Language::assumptions(specification);
    std::vector<Req> guarantees = Language::guarantees(specification);
    // Weakening the assume-guarantee specification means weakening a guarantee
    // but *strengthening* an assumption, so the direction follows the side. It
    // was a config flag until 2026-08-26, kept only so the two directions could
    // be crossed as an experiment factor; no sweep ever crossed them and
    // gen_configs.py could not emit the key.
    const bool is_assumption = idx < n_assumptions;
    const Direction direction = is_assumption != strengthening
                                    ? Direction::Strengthen
                                    : Direction::Weaken;
    // Without atoms, mutate_formula's structural rewrites cannot draw a
    // replacement atom; leave the specification unchanged. An existing
    // assumption draws from the same pool as a freshly added one, inputs plus
    // outputs, as guarantees do; which atoms a trigger may draw from is the
    // language's own (see OrderedLanguage<Specification>::mutate_slot).
    if (!Language::can_rewrite(pools)) {
        return specification;
    }
    // Both requirement lists live behind the same mutate-then-dedup-check
    // logic; pick the target and its local index so that logic appears once.
    // Exactly one slot rewrite happens either way, keeping the RNG draw
    // sequence (and thus seed reproducibility) identical to the two-arm form.
    std::vector<Req>& target = is_assumption ? assumptions : guarantees;
    const std::size_t local_idx = is_assumption ? idx : idx - n_assumptions;
    bool free_rewrite = false;
    const bool sideways = sideways_slot(parent, cfg, idx);
    target[local_idx] = Language::mutate_slot(
        target[local_idx], specification, pools, direction, random_source,
        sideways || (strengthening && mode == GateRealizable::Towards)
            ? Language::free_rewrite_rates(cfg)
            : cfg,
        &free_rewrite, scale);
    if (creates_duplicate(target, local_idx)) {
        return specification;
    }
    Spec mutated = Language::with_slots(specification, std::move(assumptions),
                                        std::move(guarantees));
    if (sideways && !sideways_kept(specification, mutated)) {
        return specification;
    }
    // The directed arms move the way the gate allows by construction, so only
    // a free rewrite needs sorting. Returning the parent leaves an offspring
    // equal to it, which deduplication removes.
    if (gate != Gate::None && free_rewrite &&
        !admitted_by_gate(gate, specification, mutated)) {
        return specification;
    }
    return mutated;
}

}  // namespace

Specification mutate_specification(const Specification& specification,
                                   const RandomSource& random_source,
                                   const Config& cfg,
                                   const ParentContext* parent, bool* stepped) {
    return mutate_specification_impl(specification, random_source, cfg, parent,
                                     stepped);
}

psp::Specification psp::mutate_specification(
    const psp::Specification& specification, const RandomSource& random_source,
    const Config& cfg, const ParentContextT<psp::Specification>* parent,
    bool* stepped) {
    return mutate_specification_impl(specification, random_source, cfg, parent,
                                     stepped);
}

namespace {

std::mutex g_step_pending_mutex;
std::vector<Specification> g_step_pending;
std::vector<psp::Specification> g_psp_step_pending;

// Counts the offspring in @p pending that @p scored proves realizable, and
// clears @p pending.
template <typename Spec>
void settle_steps(const std::vector<Scored<Spec>>& scored,
                  std::optional<std::size_t> status_index,
                  std::vector<Spec>& pending) {
    if (pending.empty()) {
        return;
    }
    if (status_index.has_value()) {
        std::unordered_set<Spec> realizable;
        for (const Scored<Spec>& entry : scored) {
            if (*status_index < entry.objectives.size() &&
                entry.objectives[*status_index] >= k_status_realizable) {
                realizable.insert(entry.specification);
            }
        }
        for (const Spec& offspring : pending) {
            if (realizable.count(offspring) != 0) {
                DirectionGateStats::n_steps_realizable++;
            }
        }
    }
    pending.clear();
}

}  // namespace

void DirectionGateStats::note_offspring(bool stepped,
                                        const Specification& offspring) {
    if (!stepped) {
        return;
    }
    const std::scoped_lock lock(g_step_pending_mutex);
    g_step_pending.push_back(offspring);
}

void DirectionGateStats::settle(
    const std::vector<Scored<Specification>>& scored,
    std::optional<std::size_t> status_index) {
    const std::scoped_lock lock(g_step_pending_mutex);
    settle_steps(scored, status_index, g_step_pending);
}

void DirectionGateStats::note_offspring(bool stepped,
                                        const psp::Specification& offspring) {
    if (!stepped) {
        return;
    }
    const std::scoped_lock lock(g_step_pending_mutex);
    g_psp_step_pending.push_back(offspring);
}

void DirectionGateStats::settle(
    const std::vector<Scored<psp::Specification>>& scored,
    std::optional<std::size_t> status_index) {
    const std::scoped_lock lock(g_step_pending_mutex);
    settle_steps(scored, status_index, g_psp_step_pending);
}

Requirement OrderedLanguage<Specification>::mutate_slot(
    const Requirement& req, const Specification& spec,
    const MutationPools& pools, Direction direction,
    const RandomSource& random_source, const Config& cfg, bool* free_rewrite,
    StepScale scale) {
    // Trigger atoms come from the inputs alone where there are any (see
    // mutate_specification).
    const std::vector<std::string>& condition_atoms =
        spec.m_in_atoms.empty() ? pools.atoms : spec.m_in_atoms;
    return mutate_requirement_tracked(
        req, pools.atoms, condition_atoms, direction, pools.timings,
        spec.m_modes, random_source, cfg.mutation, free_rewrite, scale);
}

Config OrderedLanguage<Specification>::free_rewrite_rates(const Config& cfg) {
    Config free = cfg;
    free.mutation.p_timing = 0.0;
    free.mutation.p_condition_type = 0.0;
    free.mutation.p_scope = 0.0;
    free.mutation.p_monotone = 0.0;
    return free;
}
