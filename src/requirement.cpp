#include "requirement.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <functional>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "live_slots.hpp"
#include "prop_formula/atoms.hpp"

namespace {

std::string prefix_atom_name(const std::string& name) {
    if (is_constant_atom(name)) {
        return name;
    }
    return std::string(k_atom_prefix) + name;
}

std::string unprefix_atom_name(const std::string& name) {
    const std::string prefix(k_atom_prefix);
    if (name.compare(0, prefix.size(), prefix) == 0) {
        return name.substr(prefix.size());
    }
    return name;
}

Formula rewrite_atom_names(
    const Formula& formula,
    const std::function<std::string(const std::string&)>& transform) {
    return formula.rewrite_subtrees(
        [&transform](const Formula::Subtree& node) -> std::optional<Formula> {
            if (const std::string* name = node.atom_name()) {
                return Formula::make_atom(transform(*name));
            }
            return std::nullopt;
        });
}

std::vector<std::string> transform_atom_vector(
    const std::vector<std::string>& atoms,
    const std::function<std::string(const std::string&)>& transform) {
    std::vector<std::string> result;
    result.reserve(atoms.size());
    for (const std::string& atom : atoms) {
        result.push_back(transform(atom));
    }
    return result;
}

// @p count copies of `head op X(`, then @p last, then @p count closing
// brackets: the nesting head op X(head op X(... op X(last))). Written in one
// pass rather than by wrapping the string once per tick, which copied the
// whole of it every time.
std::string expand_chain(const std::string& head, const char* connective,
                         const std::string& last, std::size_t count) {
    std::string link = head;
    link += connective;
    link += "X(";
    std::string result;
    result.reserve((count * (link.size() + 1)) + last.size());
    for (std::size_t i = 0; i < count; ++i) {
        result += link;
    }
    result += last;
    result.append(count, ')');
    return result;
}

// Expands F[0..n] R as R | X(R | X(... | X R)) (n nestings of X).
std::string expand_within(const std::string& response, std::size_t ticks) {
    return expand_chain(response, " | ", response, ticks);
}

// Expands G[0..n] R as R & X(R & X(... & X R)) (n nestings of X).
std::string expand_for(const std::string& response, std::size_t ticks) {
    return expand_chain(response, " & ", response, ticks);
}

// Expands G[0..n](!R) & F[n+1..n+1] R as !R & X(!R & X(... & X R))
// (n+1 nestings of !R followed by R). Implements FRET "after n":
// (for n ¬R) ∧ (within (n+1) R) = ¬R at t=0..n, R at t=n+1. For n=0 this is
// !R & X(R): R must not hold at the condition tick, but must hold at the
// next one.
std::string expand_after(const std::string& response, std::size_t ticks) {
    return expand_chain("!" + response, " & ", response, ticks + 1);
}

// --- Scopes ---------------------------------------------------------------
//
// A scope restricts the interval over which a requirement is enforced, so a
// bounded obligation that would run past the end of that interval is
// discharged at the boundary instead of having to complete. Every function
// below takes that boundary as a string, empty meaning "no boundary": either
// the requirement is unscoped, or its scope runs to the end of the trace. The
// empty case must reproduce the pre-scope output byte for byte, since every
// archived run, every cache key and the determinism goldens are recorded
// against it.
//
// The whole construction is validated against the vendored FRET formaliser
// over the scope x condition x timing cross product; see
// test_scope_agrees_with_formaliser.

// The point immediately *before* the mode rises. FRET's start-of-mode marker.
// The operand of X is parenthesised: SPOT reads `Xm` as X(m), but our own
// parser and black read it as a single atom `Xm` that no trace ever sets.
std::string start_of_mode(const std::string& mode) {
    return "((!" + mode + ") & X(" + mode + "))";
}

// The last point at which the mode still holds. FRET's end-of-mode marker.
std::string end_of_mode(const std::string& mode) {
    return "(" + mode + " & X(!" + mode + "))";
}

// F[0,ticks] response, discharged early at the boundary.
std::string within_body(const std::string& response, std::size_t ticks,
                        const std::string& boundary) {
    std::string base = "(" + expand_within(response, ticks) + ")";
    // The boundary disjunct spans [0, ticks-1], an empty interval at zero
    // ticks: the obligation falls due at the very point the scope is entered,
    // so there is no room for the boundary to pre-empt it. FRET prints this
    // case as the degenerate `F[0,-1] ...`, which SPOT refuses to parse, so
    // reproducing it would emit LTL no tool downstream can read.
    if (boundary.empty() || ticks == 0) {
        return base;
    }
    return "(" + base + " | (" + expand_within(boundary, ticks - 1) + "))";
}

// G[0,ticks] response, discharged early at the boundary.
std::string for_body(const std::string& response, std::size_t ticks,
                     const std::string& boundary) {
    std::string base = "(" + expand_for(response, ticks) + ")";
    if (boundary.empty()) {
        return base;
    }
    return "(" + base + " | (" + boundary + " R " + response + "))";
}

// FRET's untilTiming: a stop that never arrives leaves the response owed to the
// end of the interval, which the bounded disjunct discharges at the boundary.
std::string until_body(const std::string& response, const Formula& stop,
                       const std::string& boundary) {
    std::string weak_until = "(" + response + " W (" + stop.to_string() + "))";
    if (boundary.empty()) {
        return weak_until;
    }
    return "(" + weak_until + " | (" + boundary + " R " + response + "))";
}

// FRET's beforeTiming: the stop stays false up to and including the response,
// or the boundary, whichever comes first.
std::string before_body(const std::string& response, const Formula& stop,
                        const std::string& boundary) {
    const std::string not_stop = "(!(" + stop.to_string() + "))";
    if (boundary.empty()) {
        return "(" + response + " R " + not_stop + ")";
    }
    return "((" + response + " | " + boundary + ") R " + not_stop + ")";
}

// The timing obligation over @p response, discharged early at @p boundary.
std::string timing_body(const Timing& timing, const std::string& response,
                        const std::string& boundary) {
    const bool bounded = !boundary.empty();
    return std::visit(
        [&](const auto& variant) -> std::string {
            using T = std::decay_t<decltype(variant)>;
            if constexpr (std::is_same_v<T, timing::Immediately>) {
                return response;
            } else if constexpr (std::is_same_v<T, timing::NextTimepoint>) {
                return bounded ? "(" + boundary + " | X" + response + ")"
                               : "X" + response;
            } else if constexpr (std::is_same_v<T, timing::WithinTicks>) {
                return within_body(response, variant.m_ticks, boundary);
            } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
                return for_body(response, variant.m_ticks, boundary);
            } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
                if (!bounded) {
                    return "(" + expand_after(response, variant.m_ticks) + ")";
                }
                // Both halves of FRET's "after n" have to relax separately,
                // which the single X-chain expand_after builds cannot express.
                return "(" +
                       for_body("(!" + response + ")", variant.m_ticks,
                                boundary) +
                       " & " +
                       within_body(response, variant.m_ticks + 1, boundary) +
                       ")";
            } else if constexpr (std::is_same_v<T, timing::Eventually>) {
                return bounded ? "((!" + boundary + ") U " + response + ")"
                               : "F" + response;
            } else if constexpr (std::is_same_v<T, timing::Always>) {
                return bounded ? "(" + boundary + " R " + response + ")"
                               : "G" + response;
            } else if constexpr (std::is_same_v<T, timing::Until>) {
                return until_body(response, variant.m_stop, boundary);
            } else if constexpr (std::is_same_v<T, timing::Before>) {
                return before_body(response, variant.m_stop, boundary);
            } else {
                static_assert(timing::k_unhandled_timing<T>);
            }
        },
        timing);
}

// The timing whose obligation is the negation of @p timing's: within and for
// swap, eventually and always swap, and the two unbounded ones are their own
// duals. AfterTicks has no dual timing and is handled by its caller.
Timing dual_timing(const Timing& timing) {
    return std::visit(
        [](const auto& variant) -> Timing {
            using T = std::decay_t<decltype(variant)>;
            if constexpr (std::is_same_v<T, timing::WithinTicks>) {
                return timing::for_ticks(variant.m_ticks);
            } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
                return timing::within_ticks(variant.m_ticks);
            } else if constexpr (std::is_same_v<T, timing::Eventually>) {
                return timing::always();
            } else if constexpr (std::is_same_v<T, timing::Always>) {
                return timing::eventually();
            } else if constexpr (std::is_same_v<T, timing::Until>) {
                // FRET pairs until and before as each other's negation over
                // the same stop (notUntilTiming, notBeforeTiming). They are
                // not complements on an unbounded interval, where
                // `!(r W s)` and `(!r) R (!s)` differ, but the lowering
                // follows FRET rather than the logic.
                return timing::before(variant.m_stop);
            } else if constexpr (std::is_same_v<T, timing::Before>) {
                return timing::until(variant.m_stop);
            } else {
                static_assert(std::is_same_v<T, timing::Immediately> ||
                              std::is_same_v<T, timing::NextTimepoint> ||
                              std::is_same_v<T, timing::AfterTicks>);
                return variant;
            }
        },
        timing);
}

// The negation of timing_body: the obligation that the response is *not*
// delivered on this timing. The three "only" scopes constrain what happens
// outside their interval, which is exactly this.
std::string negated_timing_body(const Timing& timing,
                                const std::string& response,
                                const std::string& boundary) {
    const std::string negated = "(!" + response + ")";
    if (const auto* after = std::get_if<timing::AfterTicks>(&timing)) {
        // !((for n !r) & (within n+1 r)) == (within n r) | (for n+1 !r).
        return "(" + within_body(response, after->m_ticks, boundary) + " | " +
               for_body(negated, after->m_ticks + 1, boundary) + ")";
    }
    return timing_body(dual_timing(timing), negated, boundary);
}

// The mode as an operand of the scope templates. A bare name stands alone, so
// every bare-mode lowering is the string it always was; a formula mode is
// bracketed, since the templates place the mode beside `&`, `->` and `X`.
std::string mode_operand(const std::string& mode) {
    return is_bare_mode(mode) ? mode : "(" + mode + ")";
}

// The boundary marker whose truth ends the scope's interval, or the empty
// string where the interval runs to the end of the trace and nothing is ever
// discharged early.
std::string scope_boundary(const Scope& scope) {
    switch (scope.m_kind) {
        case ScopeKind::Global:
        case ScopeKind::After:
        case ScopeKind::OnlyBefore:
            return "";
        case ScopeKind::In:
        case ScopeKind::OnlyAfter:
            return end_of_mode(mode_operand(scope.m_mode));
        case ScopeKind::NotIn:
        case ScopeKind::Before:
        case ScopeKind::OnlyIn:
            return start_of_mode(mode_operand(scope.m_mode));
    }
    assert(false);
    __builtin_unreachable();
}

// Places the conditioned obligation @p inner at the start of the scope's
// interval, and at every later re-entry where the interval repeats.
std::string scope_wrap(const Scope& scope, const std::string& inner) {
    const std::string mode = mode_operand(scope.m_mode);
    const std::string som = start_of_mode(mode);
    const std::string eom = end_of_mode(mode);
    switch (scope.m_kind) {
        case ScopeKind::Global:
        // "only after" constrains the prefix running up to the mode's last
        // point, which starts at t=0, so the obligation needs no placing. Its
        // boundary does all the work.
        case ScopeKind::OnlyAfter:
            return inner;
        case ScopeKind::In:
            return "(G((!" + som + ") | X(" + inner + ")) & (" + mode + " -> " +
                   inner + "))";
        // "only in" constrains everything outside the mode, which is the same
        // interval "except in" enforces over, so the two share a wrapper and
        // differ only in that this one negates the obligation.
        case ScopeKind::NotIn:
        case ScopeKind::OnlyIn:
            return "(G((!" + eom + ") | X(" + inner + ")) & ((!" + mode +
                   ") -> " + inner + "))";
        case ScopeKind::Before:
            return "(" + inner + " | " + mode + ")";
        case ScopeKind::After:
            return "(((!" + eom + ") U (" + eom + " & X(" + inner +
                   "))) | G(!" + eom + "))";
        case ScopeKind::OnlyBefore:
            return "(((!" + mode + ") -> (((!" + som + ") U (" + som + " & X(" +
                   inner + "))) | G(!" + som + "))) & (" + mode + " -> " +
                   inner + "))";
    }
    assert(false);
    __builtin_unreachable();
}

}  // namespace

bool operator<(const Timing& lhs, const Timing& rhs) {
    if (lhs.index() != rhs.index()) {
        return lhs.index() < rhs.index();
    }
    // The indices are equal, so both carry a stop or neither does.
    if (const Formula* lhs_stop = timing_stop(lhs)) {
        return *lhs_stop < *timing_stop(rhs);
    }
    const auto get_ticks = [](const Timing& tim) -> std::size_t {
        return std::visit(
            [](const auto& val) -> std::size_t {
                using T = std::decay_t<decltype(val)>;
                if constexpr (std::is_same_v<T, timing::WithinTicks> ||
                              std::is_same_v<T, timing::ForTicks> ||
                              std::is_same_v<T, timing::AfterTicks>) {
                    return val.m_ticks;
                } else {
                    // A stop timing is ordered by its stop before this runs,
                    // but the lambda is still instantiated for it.
                    static_assert(std::is_same_v<T, timing::Immediately> ||
                                  std::is_same_v<T, timing::NextTimepoint> ||
                                  std::is_same_v<T, timing::Eventually> ||
                                  std::is_same_v<T, timing::Always> ||
                                  timing::k_carries_stop<T>);
                    return 0;
                }
            },
            tim);
    };
    return get_ticks(lhs) < get_ticks(rhs);
}

bool operator==(const Timing& lhs, const Timing& rhs) {
    return !(lhs < rhs) && !(rhs < lhs);
}

const Formula* timing_stop(const Timing& timing) {
    return std::visit(
        [](const auto& variant) -> const Formula* {
            using T = std::decay_t<decltype(variant)>;
            if constexpr (timing::k_carries_stop<T>) {
                return &variant.m_stop;
            } else {
                static_assert(std::is_same_v<T, timing::Immediately> ||
                              std::is_same_v<T, timing::NextTimepoint> ||
                              std::is_same_v<T, timing::WithinTicks> ||
                              std::is_same_v<T, timing::ForTicks> ||
                              std::is_same_v<T, timing::AfterTicks> ||
                              std::is_same_v<T, timing::Eventually> ||
                              std::is_same_v<T, timing::Always>);
                return nullptr;
            }
        },
        timing);
}

bool operator<(const Scope& lhs, const Scope& rhs) {
    if (lhs.m_kind != rhs.m_kind) {
        return lhs.m_kind < rhs.m_kind;
    }
    return lhs.m_mode < rhs.m_mode;
}

bool operator==(const Scope& lhs, const Scope& rhs) {
    return lhs.m_kind == rhs.m_kind && lhs.m_mode == rhs.m_mode;
}

bool is_bare_mode(const std::string& mode) {
    return !mode.empty() && std::all_of(mode.begin(), mode.end(), [](char chr) {
        return std::isalnum(static_cast<unsigned char>(chr)) != 0 || chr == '_';
    });
}

std::string canonical_mode(const std::string& mode) {
    if (is_bare_mode(mode)) {
        return mode;
    }
    const std::optional<Formula> formula = Formula::try_parse(mode);
    if (!formula || !formula->is_propositional()) {
        throw std::invalid_argument("scope mode '" + mode +
                                    "' is neither a signal name nor a "
                                    "propositional formula");
    }
    return formula->to_string();
}

std::vector<std::string> scope_mode_atoms(const Scope& scope) {
    if (scope.is_global()) {
        return {};
    }
    if (is_bare_mode(scope.m_mode)) {
        return {scope.m_mode};
    }
    std::unordered_set<std::string> found;
    collect_atoms(Formula(scope.m_mode), found);
    std::vector<std::string> atoms;
    for (const std::string& name : found) {
        if (!is_constant_atom(name)) {
            atoms.push_back(name);
        }
    }
    std::sort(atoms.begin(), atoms.end());
    return atoms;
}

bool is_only_scope(ScopeKind kind) {
    return kind == ScopeKind::OnlyIn || kind == ScopeKind::OnlyBefore ||
           kind == ScopeKind::OnlyAfter;
}

namespace {

// `within 0` or `for 0`, which the loader reads as `immediately`. The tick
// conditions below hold only from one tick up, so neither may reach them.
[[maybe_unused]] bool is_zero_tick_bound(const Timing& timing) {
    return std::visit(
        [](const auto& value) -> bool {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, timing::WithinTicks> ||
                          std::is_same_v<T, timing::ForTicks>) {
                return value.m_ticks == 0;
            } else {
                return false;
            }
        },
        timing);
}

// The Global-scope order behind timing_implies, reflexive.
bool global_timing_implies(const Timing& upper, const Timing& lower) {
    if (upper == lower) {
        return true;
    }
    return std::visit(
        [](const auto& strong, const auto& weak) -> bool {
            using S = std::decay_t<decltype(strong)>;
            using W = std::decay_t<decltype(weak)>;
            constexpr bool from_for = std::is_same_v<S, timing::ForTicks>;
            constexpr bool from_point =
                std::is_same_v<S, timing::Immediately> ||
                std::is_same_v<S, timing::NextTimepoint>;
            constexpr bool from_deadline =
                std::is_same_v<S, timing::WithinTicks> ||
                std::is_same_v<S, timing::AfterTicks>;
            constexpr bool from_bottom_or_stop =
                std::is_same_v<S, timing::Eventually> ||
                timing::k_carries_stop<S>;
            constexpr bool into_within = std::is_same_v<W, timing::WithinTicks>;
            constexpr bool into_point_or_within =
                std::is_same_v<W, timing::Immediately> ||
                std::is_same_v<W, timing::NextTimepoint> || into_within;
            if constexpr (std::is_same_v<S, timing::Always>) {
                return !std::is_same_v<W, timing::AfterTicks> &&
                       !std::is_same_v<W, timing::Before>;
            } else if constexpr (std::is_same_v<W, timing::Eventually>) {
                return !timing::k_carries_stop<S>;
            } else if constexpr (from_for) {
                if constexpr (std::is_same_v<W, timing::ForTicks>) {
                    return strong.m_ticks > weak.m_ticks;
                }
                return into_point_or_within;
            } else if constexpr (from_point) {
                return into_within;
            } else if constexpr (from_deadline) {
                if constexpr (into_within) {
                    return weak.m_ticks > strong.m_ticks;
                }
                // `after 0` is `!r & X r`, which holds `r` at the next tick.
                if constexpr (std::is_same_v<S, timing::AfterTicks> &&
                              std::is_same_v<W, timing::NextTimepoint>) {
                    return strong.m_ticks == 0;
                }
                return false;
            } else if constexpr (from_bottom_or_stop) {
                return false;
            } else {
                static_assert(timing::k_unhandled_timing<S>);
            }
        },
        upper, lower);
}

}  // namespace

bool timing_implies(const Timing& stronger, const Timing& weaker,
                    ScopeKind scope) {
    assert(!is_zero_tick_bound(stronger) && !is_zero_tick_bound(weaker));
    switch (scope) {
        case ScopeKind::Global:
        case ScopeKind::After:
            return global_timing_implies(stronger, weaker);
        case ScopeKind::In:
        case ScopeKind::NotIn:
        case ScopeKind::Before: {
            const bool discharged_at_boundary =
                std::holds_alternative<timing::NextTimepoint>(stronger) ||
                std::holds_alternative<timing::WithinTicks>(stronger) ||
                std::holds_alternative<timing::AfterTicks>(stronger);
            if (discharged_at_boundary &&
                std::holds_alternative<timing::Eventually>(weaker)) {
                return false;
            }
            return global_timing_implies(stronger, weaker);
        }
        case ScopeKind::OnlyIn:
        case ScopeKind::OnlyBefore:
        case ScopeKind::OnlyAfter: {
            if (std::holds_alternative<timing::Eventually>(stronger) &&
                std::holds_alternative<timing::Before>(weaker)) {
                return true;
            }
            if (std::holds_alternative<timing::Always>(weaker)) {
                if (std::holds_alternative<timing::Until>(stronger)) {
                    return false;
                }
                const bool for_or_next =
                    std::holds_alternative<timing::ForTicks>(stronger) ||
                    std::holds_alternative<timing::NextTimepoint>(stronger);
                if (scope != ScopeKind::OnlyBefore && for_or_next) {
                    return false;
                }
            }
            return global_timing_implies(weaker, stronger);
        }
    }
    assert(false);
    __builtin_unreachable();
}

// The scope order depends on the timing and the condition type, because the
// scope boundary relaxes a bounded obligation but *tightens* an unbounded one:
// `in m ... eventually r` demands the response arrive before the mode ends,
// which global scope does not, so `global => in` holds at `always` and fails at
// `eventually`. Measured tick counts 2 and 4 give identical orders, so the
// table is independent of n. `until` and `before`, measured at an atom stop and
// at a conjunction, fall in the same cells as the tick-bounded timings, so it
// is independent of the stop too.
//
// `notin => before` is the one edge holding in every cell: the interval
// strictly before the first entry into the mode is contained in the set of
// points where the mode does not hold.
//
// The three "only" scopes are an antichain in every cell -- each constrains a
// different complement -- so a requirement already carrying one cannot move on
// this field at all.
std::vector<ScopeEdge> scope_edges(const Timing& timing,
                                   ConditionType condition_type) {
    const ScopeEdge notin_before{ScopeKind::NotIn, ScopeKind::Before};
    std::vector<ScopeEdge> from_global{{ScopeKind::Global, ScopeKind::In},
                                       {ScopeKind::Global, ScopeKind::NotIn},
                                       {ScopeKind::Global, ScopeKind::Before},
                                       {ScopeKind::Global, ScopeKind::After},
                                       notin_before};
    const bool is_eventually =
        std::holds_alternative<timing::Eventually>(timing);
    const bool is_always = std::holds_alternative<timing::Always>(timing);
    if (is_eventually) {
        // Under `eventually` the boundary turns `F r` into `!boundary U r`, a
        // strengthening, so global sits below three of the four scopes.
        if (condition_type == ConditionType::Continual) {
            return {{ScopeKind::Global, ScopeKind::After}, notin_before};
        }
        return {notin_before};
    }
    if (condition_type == ConditionType::Continual || is_always) {
        return from_global;
    }
    // A trigger's rising edge is itself confined by the boundary, which costs
    // the three edges a continual condition keeps.
    return {{ScopeKind::Global, ScopeKind::Before}, notin_before};
}

bool scope_implies(const Scope& stronger, const Scope& weaker,
                   const Timing& timing, ConditionType condition_type) {
    if (stronger == weaker) {
        return true;
    }
    // Global implies the scoped form for every mode; between two scoped forms
    // an edge holds one mode at a time.
    if (!stronger.is_global() && stronger.m_mode != weaker.m_mode) {
        return false;
    }
    const std::vector<ScopeEdge> edges = scope_edges(timing, condition_type);
    return std::any_of(edges.begin(), edges.end(), [&](const ScopeEdge& edge) {
        return edge.m_stronger == stronger.m_kind &&
               edge.m_weaker == weaker.m_kind;
    });
}

Requirement::Requirement(Formula condition, Formula response, Timing timing,
                         ConditionType condition_type, bool weakenable,
                         bool removed, Scope scope)
    : m_condition(std::move(condition)),
      m_response(std::move(response)),
      m_timing(std::move(timing)),
      m_condition_type(condition_type),
      // Ahead of m_ltl in the member order, and it has to stay there:
      // requirement_to_ltl reads the scope off *this.
      m_scope(std::move(scope)),
      m_ltl(requirement_to_ltl(*this)),
      m_weakenable(weakenable),
      m_removed(removed) {}

Requirement Requirement::fixed(Formula ltl, bool removed) {
    Requirement req(Formula::true_formula, Formula::true_formula,
                    timing::immediately(), ConditionType::Continual,
                    /*weakenable=*/false, removed);
    req.m_fixed = std::move(ltl);
    req.m_ltl = requirement_to_ltl(req);
    return req;
}

namespace {

// Removed requirements are skipped: they are not part of what the
// specification says, so they must not reach a solver.
std::string ltl_conjunction(const std::vector<Requirement>& reqs) {
    std::string out;
    bool first = true;
    for (const Requirement& req : reqs) {
        if (req.m_removed) {
            continue;
        }
        if (!first) {
            out += " & ";
        }
        out += "(" + req.m_ltl + ")";
        first = false;
    }
    // An all-removed list conjoins to nothing. Emit the unit of conjunction
    // rather than an empty string, which would produce `() -> ()`.
    if (out.empty()) {
        out = "true";
    }
    return out;
}

}  // namespace

std::string Specification::to_ltl() const {
    if (count_live(m_assumptions) == 0) {
        return ltl_conjunction(m_guarantees);
    }
    return "(" + ltl_conjunction(m_assumptions) + ") -> (" +
           ltl_conjunction(m_guarantees) + ")";
}

std::string Specification::assumption_ltl() const {
    return ltl_conjunction(m_assumptions);
}

std::string Specification::guarantee_ltl() const {
    return ltl_conjunction(m_guarantees);
}

std::vector<std::string> environment_signals(
    const Specification& specification) {
    if (specification.m_modes.empty()) {
        return specification.m_in_atoms;
    }
    const auto is_atom = [&specification](const std::string& name) {
        const auto declared_in = [&name](
                                     const std::vector<std::string>& atoms) {
            return std::find(atoms.begin(), atoms.end(), name) != atoms.end();
        };
        return declared_in(specification.m_in_atoms) ||
               declared_in(specification.m_out_atoms);
    };
    std::vector<std::string> signals = specification.m_in_atoms;
    for (const std::string& mode : specification.m_modes) {
        if (!is_atom(mode)) {
            signals.push_back(mode);
        }
    }
    return signals;
}

std::size_t count_live(const std::vector<Requirement>& reqs) {
    return count_live_slots(reqs);
}

std::vector<std::size_t> live_indices(const std::vector<Requirement>& reqs) {
    return live_slot_indices(reqs);
}

bool operator<(const Requirement& lhs, const Requirement& rhs) {
    if (lhs.m_timing < rhs.m_timing || rhs.m_timing < lhs.m_timing) {
        return lhs.m_timing < rhs.m_timing;
    }
    if (lhs.m_condition < rhs.m_condition) {
        return true;
    }
    if (rhs.m_condition < lhs.m_condition) {
        return false;
    }
    if (lhs.m_response < rhs.m_response) {
        return true;
    }
    if (rhs.m_response < lhs.m_response) {
        return false;
    }
    if (lhs.m_condition_type != rhs.m_condition_type) {
        return lhs.m_condition_type < rhs.m_condition_type;
    }
    if (lhs.m_scope < rhs.m_scope) {
        return true;
    }
    if (rhs.m_scope < lhs.m_scope) {
        return false;
    }
    if (lhs.m_ltl != rhs.m_ltl) {
        return lhs.m_ltl < rhs.m_ltl;
    }
    if (lhs.m_weakenable != rhs.m_weakenable) {
        return !lhs.m_weakenable && rhs.m_weakenable;
    }
    if (lhs.m_removed != rhs.m_removed) {
        return !lhs.m_removed && rhs.m_removed;
    }
    // Last, so requirements that are not fixed keep the order they had before
    // fixed requirements existed.
    return lhs.m_fixed < rhs.m_fixed;
}

bool operator==(const Requirement& lhs, const Requirement& rhs) {
    return !(lhs.m_timing < rhs.m_timing) && !(rhs.m_timing < lhs.m_timing) &&
           lhs.m_condition == rhs.m_condition &&
           lhs.m_response == rhs.m_response &&
           lhs.m_condition_type == rhs.m_condition_type &&
           lhs.m_scope == rhs.m_scope && lhs.m_ltl == rhs.m_ltl &&
           lhs.m_weakenable == rhs.m_weakenable &&
           lhs.m_removed == rhs.m_removed && lhs.m_fixed == rhs.m_fixed;
}

Specification::Specification(std::vector<Requirement> assumptions,
                             std::vector<Requirement> guarantees,
                             std::vector<std::string> in_atoms,
                             std::vector<std::string> out_atoms,
                             std::vector<std::string> modes)
    : m_in_atoms(std::move(in_atoms)),
      m_out_atoms(std::move(out_atoms)),
      m_modes(std::move(modes)) {
    auto deduplicate =
        [](std::vector<Requirement> reqs) -> std::vector<Requirement> {
        std::set<Requirement> seen;
        std::vector<Requirement> unique;
        for (auto& req : reqs) {
            // A tombstone holds its slot, so two equal ones are both kept:
            // merging them would shift every later slot off its index.
            if (req.m_removed || seen.insert(req).second) {
                unique.push_back(std::move(req));
            }
        }
        return unique;
    };
    m_assumptions = deduplicate(std::move(assumptions));
    m_guarantees = deduplicate(std::move(guarantees));
}

// A mode is an atom of the lowered formula like any other, so it is tagged
// alongside the condition and response atoms: an untagged mode named `Grant`
// would lex as G applied to `rant`, which is the whole reason the tag exists.
Scope rewrite_scope_mode(
    const Scope& scope,
    const std::function<std::string(const std::string&)>& transform) {
    if (scope.is_global()) {
        return scope;
    }
    if (is_bare_mode(scope.m_mode)) {
        return Scope{scope.m_kind, transform(scope.m_mode)};
    }
    return Scope{
        scope.m_kind,
        rewrite_atom_names(Formula(scope.m_mode), transform).to_string()};
}

// A stop condition is a formula over the specification's atoms, tagged like the
// condition it is drawn alongside.
Timing rewrite_timing_atoms(
    const Timing& timing,
    const std::function<std::string(const std::string&)>& transform) {
    return std::visit(
        [&transform](const auto& variant) -> Timing {
            using T = std::decay_t<decltype(variant)>;
            if constexpr (std::is_same_v<T, timing::Until>) {
                return timing::until(
                    rewrite_atom_names(variant.m_stop, transform));
            } else if constexpr (std::is_same_v<T, timing::Before>) {
                return timing::before(
                    rewrite_atom_names(variant.m_stop, transform));
            } else {
                static_assert(!timing::k_carries_stop<T>);
                return variant;
            }
        },
        timing);
}

Requirement add_atom_prefix(const Requirement& req) {
    if (req.m_fixed) {
        return Requirement::fixed(
            rewrite_atom_names(*req.m_fixed, prefix_atom_name), req.m_removed);
    }
    return Requirement(rewrite_atom_names(req.m_condition, prefix_atom_name),
                       rewrite_atom_names(req.m_response, prefix_atom_name),
                       rewrite_timing_atoms(req.m_timing, prefix_atom_name),
                       req.m_condition_type, req.m_weakenable, req.m_removed,
                       rewrite_scope_mode(req.m_scope, prefix_atom_name));
}

Requirement strip_atom_prefix(const Requirement& req) {
    if (req.m_fixed) {
        return Requirement::fixed(
            rewrite_atom_names(*req.m_fixed, unprefix_atom_name),
            req.m_removed);
    }
    return Requirement(rewrite_atom_names(req.m_condition, unprefix_atom_name),
                       rewrite_atom_names(req.m_response, unprefix_atom_name),
                       rewrite_timing_atoms(req.m_timing, unprefix_atom_name),
                       req.m_condition_type, req.m_weakenable, req.m_removed,
                       rewrite_scope_mode(req.m_scope, unprefix_atom_name));
}

Specification add_atom_prefix(const Specification& spec) {
    auto map_prefix = [](const std::vector<Requirement>& reqs) {
        std::vector<Requirement> result;
        result.reserve(reqs.size());
        for (const Requirement& req : reqs) {
            result.push_back(add_atom_prefix(req));
        }
        return result;
    };
    return Specification(
        map_prefix(spec.m_assumptions), map_prefix(spec.m_guarantees),
        transform_atom_vector(spec.m_in_atoms, prefix_atom_name),
        transform_atom_vector(spec.m_out_atoms, prefix_atom_name),
        transform_atom_vector(spec.m_modes, prefix_atom_name));
}

Specification strip_atom_prefix(const Specification& spec) {
    auto map_strip = [](const std::vector<Requirement>& reqs) {
        std::vector<Requirement> result;
        result.reserve(reqs.size());
        for (const Requirement& req : reqs) {
            result.push_back(strip_atom_prefix(req));
        }
        return result;
    };
    return Specification(
        map_strip(spec.m_assumptions), map_strip(spec.m_guarantees),
        transform_atom_vector(spec.m_in_atoms, unprefix_atom_name),
        transform_atom_vector(spec.m_out_atoms, unprefix_atom_name),
        transform_atom_vector(spec.m_modes, unprefix_atom_name));
}

bool operator<(const Specification& lhs, const Specification& rhs) {
    if (lhs.m_assumptions != rhs.m_assumptions) {
        return lhs.m_assumptions < rhs.m_assumptions;
    }
    return lhs.m_guarantees < rhs.m_guarantees;
}

bool operator==(const Specification& lhs, const Specification& rhs) {
    return lhs.m_assumptions == rhs.m_assumptions &&
           lhs.m_guarantees == rhs.m_guarantees &&
           lhs.m_in_atoms == rhs.m_in_atoms &&
           lhs.m_out_atoms == rhs.m_out_atoms && lhs.m_modes == rhs.m_modes;
}

std::string to_string(const Timing& timing) {
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, timing::Immediately>) {
                return "immediately";
            } else if constexpr (std::is_same_v<T, timing::NextTimepoint>) {
                return "at the next timepoint";
            } else if constexpr (std::is_same_v<T, timing::WithinTicks>) {
                return "within " + std::to_string(value.m_ticks) + " ticks";
            } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
                return "for " + std::to_string(value.m_ticks) + " ticks";
            } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
                return "after " + std::to_string(value.m_ticks) + " ticks";
            } else if constexpr (std::is_same_v<T, timing::Eventually>) {
                return "eventually";
            } else if constexpr (std::is_same_v<T, timing::Always>) {
                return "always";
            } else if constexpr (std::is_same_v<T, timing::Until>) {
                return "until " + value.m_stop.to_string();
            } else if constexpr (std::is_same_v<T, timing::Before>) {
                return "before " + value.m_stop.to_string();
            } else {
                static_assert(timing::k_unhandled_timing<T>);
            }
        },
        timing);
}

std::string to_string(ConditionType condition_type) {
    switch (condition_type) {
        case ConditionType::Trigger:
            return "upon";
        case ConditionType::Continual:
            return "whenever";
    }
    assert(false);
    __builtin_unreachable();
}

std::string to_string(const Scope& scope) {
    const std::string mode = mode_operand(scope.m_mode);
    // FRET's grammar takes only a mode name after `in` (`scope_mode` is an
    // ID), and spells the same scope over a condition with `while`, which it
    // lowers as `in` with the condition for the mode. A formula mode prints
    // that way; a bare mode keeps `in`, so its text is unchanged.
    const char* inside = is_bare_mode(scope.m_mode) ? "in " : "while ";
    switch (scope.m_kind) {
        case ScopeKind::Global:
            return "";
        case ScopeKind::In:
            return inside + mode;
        // FRET's grammar spells this one "except in" (or "unless in", or "when
        // not in"). A bare "not in" is a parse error there, so the internal
        // NotIn name and the FRETish text deliberately differ.
        case ScopeKind::NotIn:
            return "except " + (inside + mode);
        case ScopeKind::Before:
            return "before " + mode;
        case ScopeKind::After:
            return "after " + mode;
        case ScopeKind::OnlyIn:
            return "only " + (inside + mode);
        case ScopeKind::OnlyBefore:
            return "only before " + mode;
        case ScopeKind::OnlyAfter:
            return "only after " + mode;
    }
    assert(false);
    __builtin_unreachable();
}

std::string Requirement::scope_to_string() const {
    return ::to_string(m_scope);
}

std::string Requirement::condition_to_string() const {
    // requirement_to_ltl only drops the G(...) wrapper for a true condition
    // when m_condition_type is Trigger (a trigger on an always-true
    // condition reduces to a bare initial obligation); for Continual it
    // always emits G(condition -> body), so the FRETish must keep an
    // explicit condition clause here too — omitting it makes the formaliser
    // CLI treat the requirement as unscoped and drop the G, silently
    // changing "always" into "only at the initial timepoint".
    if (m_condition == Formula::true_formula &&
        m_condition_type == ConditionType::Trigger) {
        return "";
    }
    return ::to_string(m_condition_type) + " " + m_condition.to_string();
}

std::string Requirement::to_string() const {
    if (m_fixed) {
        return "Fixed: " + m_fixed->to_string();
    }
    const std::string scope = scope_to_string();
    return (scope.empty() ? std::string() : scope + " ") +
           condition_to_string() + " C shall " + ::to_string(m_timing) +
           " satisfy " + m_response.to_string();
}

std::string Specification::to_string() const {
    std::string result;
    const auto append = [&result](const std::vector<Requirement>& reqs) {
        for (const Requirement& req : reqs) {
            if (req.m_removed) {
                continue;
            }
            if (!result.empty()) {
                result += "\n";
            }
            result += req.to_string();
        }
    };
    append(m_assumptions);
    append(m_guarantees);
    return result;
}

bool specification_has_false_condition(const Specification& specification) {
    // A removed requirement is exempt: its residual condition is not part of
    // the specification, so it must not make one read as vacuous.
    auto condition_is_false = [](const Requirement& req) {
        return !req.m_removed && req.m_condition.atom_name() == "false";
    };
    return std::any_of(specification.m_assumptions.begin(),
                       specification.m_assumptions.end(), condition_is_false) ||
           std::any_of(specification.m_guarantees.begin(),
                       specification.m_guarantees.end(), condition_is_false);
}

std::string requirement_to_ltl(const Requirement& requirement) {
    if (requirement.m_fixed) {
        return requirement.m_fixed->to_string();
    }
    // FRETISH conditions and responses are propositional; the temporal
    // structure comes entirely from the timing wrapper built below. Temporal
    // operators in a condition/response would be double-wrapped and produce
    // malformed LTL, so guard the invariant here.
    assert(requirement.m_condition.is_propositional());
    assert(requirement.m_response.is_propositional());
    assert(timing_stop(requirement.m_timing) == nullptr ||
           timing_stop(requirement.m_timing)->is_propositional());
    const std::string condition_str =
        "(" + requirement.m_condition.to_string() + ")";
    const std::string response_str =
        "(" + requirement.m_response.to_string() + ")";

    const Scope& scope = requirement.m_scope;
    const std::string boundary = scope_boundary(scope);
    // An "only" scope says the response is delivered *only* inside its
    // interval, so what it constrains is the interval's complement, and the
    // obligation carried there is the negation of the timing's.
    const std::string body =
        is_only_scope(scope.m_kind)
            ? negated_timing_body(requirement.m_timing, response_str, boundary)
            : timing_body(requirement.m_timing, response_str, boundary);

    const bool bounded = !boundary.empty();
    if (requirement.m_condition_type == ConditionType::Continual) {
        const std::string obligation =
            "(" + condition_str + " -> " + body + ")";
        return scope_wrap(scope, bounded
                                     ? "(" + boundary + " R " + obligation + ")"
                                     : "G" + obligation);
    }
    // Trigger: fires on rising edge (!C & X(C)) -> X(body), plus bare (C ->
    // body) at t=0.  When C is the constant true the rising-edge clause is
    // vacuously true (!(true) is always false), so the formula collapses to
    // just the initial obligation.  Emitting the full G form causes black's
    // BMC to time out on deeply-nested X bodies even though it is trivially
    // satisfied.  The collapse survives a scope by the same algebra: the
    // rising-edge half becomes `boundary R true`, which is true.
    if (requirement.m_condition.to_string() == "true") {
        return scope_wrap(scope, condition_str + " -> " + body);
    }
    if (!bounded) {
        return scope_wrap(
            scope, "G((!" + condition_str + " & X" + condition_str + ") -> X(" +
                       body + ")) & (" + condition_str + " -> " + body + ")");
    }
    // Inside a bounded scope the rising edge itself has to be confined: an edge
    // at the boundary belongs to the next interval, not this one, so the
    // boundary is excluded from both the edge and the point the body lands on.
    return scope_wrap(scope, "((" + boundary + " R (((!" + condition_str +
                                 ") & (X" + condition_str + " & (!" + boundary +
                                 "))) -> (X(" + body + ") & (!" + boundary +
                                 ")))) & (" + condition_str + " -> " + body +
                                 "))");
}
