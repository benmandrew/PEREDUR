#include "psp/implication.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

#include "filter/implication_check.hpp"
#include "prop_formula.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"

namespace psp {

namespace {

using pattern::Absence;
using pattern::BoundedExistence;
using pattern::BoundedInvariance;
using pattern::BoundedRecurrence;
using pattern::BoundedResponse;
using pattern::ConstrainedChain;
using pattern::Existence;
using pattern::MaxDuration;
using pattern::MinDuration;
using pattern::Precedence;
using pattern::PrecedenceChain12;
using pattern::PrecedenceChain21;
using pattern::Response;
using pattern::ResponseChain12;
using pattern::ResponseChain21;
using pattern::Universality;

template <typename T>
bool holds(const Pattern& pattern) {
    return std::holds_alternative<T>(pattern);
}

// The count relation inside one bounded pattern: bounded invariance and
// minimum duration strengthen as their count grows, and the others weaken.
bool count_implies(const Pattern& stronger, const Pattern& weaker) {
    // Both carry a count: the caller compares one bounded alternative.
    const std::size_t lhs = pattern_count(stronger).value_or(0);
    const std::size_t rhs = pattern_count(weaker).value_or(0);
    return holds<BoundedInvariance>(stronger) || holds<MinDuration>(stronger)
               ? lhs >= rhs
               : lhs <= rhs;
}

// The edges out of a chain pattern: each refines the base pattern it extends,
// and the constrained chain refines the response chain it constrains
// (docs/research/psp-chain-duration.md).
bool chain_implies(const Pattern& stronger, const Pattern& weaker) {
    if (holds<PrecedenceChain21>(stronger)) {
        return holds<Precedence>(weaker) || holds<PrecedenceChain12>(weaker);
    }
    const bool weaker_is_response =
        holds<Response>(weaker) || holds<ResponseChain21>(weaker);
    if (holds<ResponseChain12>(stronger)) {
        return weaker_is_response;
    }
    if (holds<ConstrainedChain>(stronger)) {
        return weaker_is_response || holds<ResponseChain12>(weaker);
    }
    return false;
}

// Whether @p stronger implies @p weaker, both chains that read T, through a
// pattern that reads no T: precedence chain 2-1 implies precedence chain 1-2
// through precedence, and response chain 1-2 and the constrained chain imply
// response chain 2-1 through response. The two T values are then unrelated.
bool implies_without_t(const Pattern& stronger, const Pattern& weaker,
                       ScopeClass in_class) {
    if (!pattern_uses_t(stronger) || !pattern_uses_t(weaker)) {
        return false;
    }
    const std::array<Pattern, 2> bases = {Precedence{}, Response{}};
    return std::any_of(bases.begin(), bases.end(), [&](const Pattern& base) {
        return pattern_implies(stronger, base, in_class) &&
               pattern_implies(base, weaker, in_class);
    });
}

// Whether @p weaker is a pattern other than bounded invariance that the
// right-open bounded invariance, which B cuts short, implies in @p in_class.
// Bounded invariance implies the right-open one, and so these too.
bool open_invariance_implies(const Pattern& stronger, const Pattern& weaker,
                             ScopeClass in_class) {
    return holds<BoundedInvariance>(stronger) &&
           !holds<BoundedInvariance>(weaker) &&
           pattern_implies(stronger, weaker, in_class);
}

// Whether bounded invariance under @p from_scope implies @p weaker under
// @p dest_scope, through the right-open bounded invariance. With no boundary
// the two bodies are one, and the right-open body is in the invariant cell.
// No chain of one-field steps reaches these: bounded invariance under a
// boundary is in the response cell.
bool implies_through_open_invariance(const Pattern& stronger,
                                     PspScopeKind from_scope,
                                     const Pattern& weaker,
                                     PspScopeKind dest_scope) {
    return scope_class(from_scope) == ScopeClass::Unbounded &&
           scope_class(dest_scope) != ScopeClass::Unbounded &&
           scope_implies(from_scope, dest_scope, PatternCell::Invariant) &&
           open_invariance_implies(stronger, weaker, scope_class(dest_scope));
}

// Whether @p stronger implies @p weaker where the two are different
// alternatives. The edges are those of `pattern_order` in
// docs/dev/psp-orders.json, which the psp_implication suite re-derives.
bool cross_pattern_implies(const Pattern& stronger, const Pattern& weaker,
                           ScopeClass in_class) {
    // Every pattern of the form "whenever P, ..." is implied by absence, which
    // never lets P hold, and by universality where the body is met by S at
    // the trigger point, save bounded invariance under a boundary, which B
    // may not cut short.
    const bool weaker_is_triggered =
        holds<BoundedResponse>(weaker) || holds<BoundedInvariance>(weaker) ||
        holds<Precedence>(weaker) || holds<Response>(weaker) ||
        holds<PrecedenceChain12>(weaker) || holds<ResponseChain21>(weaker);
    if (holds<Universality>(stronger) && holds<BoundedInvariance>(weaker)) {
        return in_class == ScopeClass::Unbounded;
    }
    return std::visit(
        [&](const auto& from) {
            using T = std::decay_t<decltype(from)>;
            if constexpr (std::is_same_v<T, Absence>) {
                return weaker_is_triggered || holds<BoundedExistence>(weaker) ||
                       holds<MinDuration>(weaker) ||
                       holds<MaxDuration>(weaker) ||
                       holds<PrecedenceChain21>(weaker) ||
                       holds<ResponseChain12>(weaker) ||
                       holds<ConstrainedChain>(weaker);
            } else if constexpr (std::is_same_v<T, Universality>) {
                // Before R leaves the scope empty where R holds at once, and
                // an empty scope has no S.
                return weaker_is_triggered ||
                       holds<BoundedRecurrence>(weaker) ||
                       (holds<Existence>(weaker) &&
                        in_class != ScopeClass::Before);
            } else if constexpr (std::is_same_v<T, BoundedInvariance>) {
                return holds<BoundedResponse>(weaker) ||
                       holds<Precedence>(weaker) || holds<Response>(weaker) ||
                       holds<PrecedenceChain12>(weaker) ||
                       holds<ResponseChain21>(weaker);
            } else if constexpr (std::is_same_v<T, BoundedResponse>) {
                return holds<Response>(weaker) ||
                       holds<ResponseChain21>(weaker);
            } else if constexpr (std::is_same_v<T, BoundedRecurrence>) {
                // A boundary discharges the recurrence, so only a scope that
                // never closes keeps these edges.
                if (in_class != ScopeClass::Unbounded) {
                    return false;
                }
                if (const auto* response =
                        std::get_if<BoundedResponse>(&weaker)) {
                    return response->m_count >= from.m_count;
                }
                return holds<Existence>(weaker) || holds<Response>(weaker) ||
                       holds<ResponseChain21>(weaker);
            } else if constexpr (std::is_same_v<T, Precedence>) {
                return holds<PrecedenceChain12>(weaker);
            } else if constexpr (std::is_same_v<T, Response>) {
                return holds<ResponseChain21>(weaker);
            } else if constexpr (k_chain_pattern<T>) {
                return chain_implies(stronger, weaker);
            } else {
                return false;
            }
        },
        stronger);
}

enum Field : std::uint8_t {
    k_pattern,
    k_scope,
    k_p,
    k_s,
    k_q,
    k_r,
    k_t,
    k_z,
    k_field_count
};

constexpr unsigned k_all_moved = (1U << k_field_count) - 1;
constexpr std::size_t k_formula_fields = 6;

// A field neither side reads takes this value, which no state reads either.
const Formula& unread() {
    static const Formula value("true");
    return value;
}

// A chain of states from `from` to `dest`, each differing from the last in one
// field and implying the next, as the FRETISH RuleSearch in
// src/filter/implication_check.cpp. A state is the set of fields already moved
// to `dest`'s value. Its pattern and scope fix which formulas it reads, and
// each formula field holds a value on both sides: where one side does not read
// a field, it takes the other side's value, which leaves its lowering as it
// was. Every step is then one measured fact under a substitution of formulas
// for the atoms p, s, q, r, t and z, and the measured facts hold over free
// atoms.
class RuleSearch {
   public:
    RuleSearch(const Requirement& from, const Requirement& dest)
        : m_from(from), m_dest(dest) {
        const std::array<const std::optional<Formula>*, k_formula_fields>
            from_fields = {&from.m_p, &from.m_s, &from.m_q,
                           &from.m_r, &from.m_t, &from.m_z};
        const std::array<const std::optional<Formula>*, k_formula_fields>
            dest_fields = {&dest.m_p, &dest.m_s, &dest.m_q,
                           &dest.m_r, &dest.m_t, &dest.m_z};
        for (std::size_t idx = 0; idx < k_formula_fields; ++idx) {
            const std::optional<Formula>& lhs = *from_fields[idx];
            const std::optional<Formula>& rhs = *dest_fields[idx];
            const Formula* either = &unread();
            if (lhs.has_value()) {
                either = &*lhs;
            } else if (rhs.has_value()) {
                either = &*rhs;
            }
            m_from_values[idx] = lhs.has_value() ? &*lhs : either;
            m_dest_values[idx] = rhs.has_value() ? &*rhs : either;
        }
    }

    bool reaches_dest() {
        unsigned start = 0;
        start |= bit(k_pattern, m_from.m_pattern == m_dest.m_pattern);
        start |= bit(k_scope, m_from.m_scope == m_dest.m_scope);
        for (std::size_t idx = 0; idx < k_formula_fields; ++idx) {
            start |= bit(formula_bit(idx),
                         *m_from_values[idx] == *m_dest_values[idx]);
        }
        return reach(start);
    }

   private:
    static unsigned bit(Field field, bool set) {
        return set ? 1U << field : 0U;
    }

    static Field formula_bit(std::size_t idx) {
        return static_cast<Field>(k_p + idx);
    }

    static bool is_moved(unsigned moved, Field field) {
        return (moved & (1U << field)) != 0;
    }

    [[nodiscard]] const Pattern& pattern_at(unsigned moved) const {
        return is_moved(moved, k_pattern) ? m_dest.m_pattern : m_from.m_pattern;
    }

    [[nodiscard]] PspScopeKind scope_at(unsigned moved) const {
        return is_moved(moved, k_scope) ? m_dest.m_scope : m_from.m_scope;
    }

    bool reach(unsigned moved) {
        if (moved == k_all_moved) {
            return true;
        }
        if (m_visited[moved]) {
            return false;
        }
        m_visited[moved] = true;
        for (unsigned field = 0; field < k_field_count; ++field) {
            const unsigned next = moved | (1U << field);
            if (next != moved && step_holds(moved, static_cast<Field>(field)) &&
                reach(next)) {
                return true;
            }
        }
        // The two joint steps. The pattern and T together, where the
        // pattern edge passes through a pattern that reads no T.
        const unsigned joint = (1U << k_pattern) | (1U << k_t);
        if ((moved & joint) == 0 &&
            implies_without_t(m_from.m_pattern, m_dest.m_pattern,
                              scope_class(scope_at(moved))) &&
            reach(moved | joint)) {
            return true;
        }
        // The pattern and the scope together, from bounded invariance with
        // no boundary.
        const unsigned open = (1U << k_pattern) | (1U << k_scope);
        if ((moved & open) == 0 &&
            implies_through_open_invariance(m_from.m_pattern, m_from.m_scope,
                                            m_dest.m_pattern, m_dest.m_scope) &&
            reach(moved | open)) {
            return true;
        }
        // The pattern and R together, under after-until, where R is monotone
        // in the right-open bounded invariance and has no polarity in bounded
        // invariance.
        const unsigned open_r = (1U << k_pattern) | (1U << k_r);
        return (moved & open_r) == 0 &&
               scope_at(moved) == PspScopeKind::AfterUntil &&
               open_invariance_implies(m_from.m_pattern, m_dest.m_pattern,
                                       ScopeClass::Bounded) &&
               onward(k_r - k_p) && reach(moved | open_r);
    }

    // Whether the state @p moved implies itself with @p field moved too.
    bool step_holds(unsigned moved, Field field) {
        const Pattern& pattern = pattern_at(moved);
        const PspScopeKind scope = scope_at(moved);
        switch (field) {
            case k_pattern:
                return pattern_implies(m_from.m_pattern, m_dest.m_pattern,
                                       scope_class(scope));
            case k_scope:
                return scope_implies(m_from.m_scope, m_dest.m_scope,
                                     pattern_cell(pattern));
            case k_p:
            case k_s:
            case k_q:
            case k_r:
            case k_t:
            case k_z:
                return formula_step(static_cast<std::size_t>(field - k_p),
                                    pattern, scope);
            case k_field_count:
                break;
        }
        assert(false);
        __builtin_unreachable();
    }

    bool formula_step(std::size_t idx, const Pattern& pattern,
                      PspScopeKind scope) {
        const std::optional<Polarity> polarity =
            field_polarity(static_cast<FormulaField>(idx), pattern, scope);
        if (!polarity.has_value()) {
            // The state does not read the field, so moving it changes nothing.
            return true;
        }
        switch (*polarity) {
            case Polarity::Monotone:
                return onward(idx);
            case Polarity::Antitone:
                return back(idx);
            case Polarity::None:
                return onward(idx) && back(idx);
        }
        assert(false);
        __builtin_unreachable();
    }

    // Each formula field has two values, so two answers cover every state:
    // [0] for `from`'s value implying `dest`'s, [1] for the converse.
    bool onward(std::size_t idx) {
        std::optional<bool>& answer = m_answers[idx][0];
        if (!answer.has_value()) {
            answer = formula_implies(*m_from_values[idx], *m_dest_values[idx]);
        }
        return *answer;
    }

    bool back(std::size_t idx) {
        std::optional<bool>& answer = m_answers[idx][1];
        if (!answer.has_value()) {
            answer = formula_implies(*m_dest_values[idx], *m_from_values[idx]);
        }
        return *answer;
    }

    const Requirement& m_from;
    const Requirement& m_dest;
    std::array<const Formula*, k_formula_fields> m_from_values{};
    std::array<const Formula*, k_formula_fields> m_dest_values{};
    std::array<bool, k_all_moved + 1> m_visited{};
    std::array<std::array<std::optional<bool>, 2>, k_formula_fields>
        m_answers{};
};

enum class Cover : std::uint8_t { None, Lowering, Rule };

// As the FRETISH rule_cover: the entry in @p req's own slot first, then the
// pool's lowerings, then the rule on the slot's entry.
Cover rule_cover(const Requirement& req, std::size_t slot,
                 const std::vector<Requirement>& pool,
                 const std::unordered_set<std::string>& pool_lowerings,
                 const RequirementImplication& implies) {
    const bool slot_live = slot < pool.size() && !pool[slot].m_removed;
    if ((slot_live && pool[slot].m_ltl == req.m_ltl) ||
        pool_lowerings.count(req.m_ltl) != 0) {
        return Cover::Lowering;
    }
    if (slot_live && implies(pool[slot], req)) {
        return Cover::Rule;
    }
    return Cover::None;
}

// Whether P has no polarity in the pattern. The count and length of P
// stretches are not monotone in P, and response chain 2-1 reads P both as its
// second stimulus and as the point its response follows.
bool p_has_no_polarity(const Pattern& pattern) {
    return holds<BoundedExistence>(pattern) || holds<MinDuration>(pattern) ||
           holds<MaxDuration>(pattern) || holds<ResponseChain21>(pattern);
}

// The polarity of T or Z in a chain, or nothing where the pattern does not
// read the field. T is a response or a cause where weakening it weakens the
// chain, and a trigger element in precedence chain 1-2 and response chain
// 2-1, where weakening it strengthens the chain. Z only forbids.
std::optional<Polarity> chain_field_polarity(FormulaField field,
                                             const Pattern& pattern) {
    if (field == FormulaField::Z) {
        return pattern_uses_z(pattern) ? std::optional(Polarity::Antitone)
                                       : std::nullopt;
    }
    if (!pattern_uses_t(pattern)) {
        return std::nullopt;
    }
    return holds<PrecedenceChain12>(pattern) || holds<ResponseChain21>(pattern)
               ? Polarity::Antitone
               : Polarity::Monotone;
}

}  // namespace

ScopeClass scope_class(PspScopeKind scope) {
    switch (scope) {
        case PspScopeKind::Globally:
        case PspScopeKind::After:
            return ScopeClass::Unbounded;
        case PspScopeKind::Between:
        case PspScopeKind::AfterUntil:
            return ScopeClass::Bounded;
        case PspScopeKind::Before:
            return ScopeClass::Before;
    }
    assert(false);
    __builtin_unreachable();
}

PatternCell pattern_cell(const Pattern& pattern) {
    return std::visit(
        [](const auto& alternative) {
            using T = std::decay_t<decltype(alternative)>;
            // B may not cut a minimum-duration stretch or a bounded
            // invariance, which puts both in the response cell
            // (docs/dev/psp.md).
            constexpr bool k_response = std::is_same_v<T, Response> ||
                                        std::is_same_v<T, BoundedResponse> ||
                                        std::is_same_v<T, BoundedInvariance> ||
                                        std::is_same_v<T, MinDuration> ||
                                        std::is_same_v<T, ResponseChain12> ||
                                        std::is_same_v<T, ResponseChain21> ||
                                        std::is_same_v<T, ConstrainedChain>;
            constexpr bool k_precedence =
                std::is_same_v<T, Precedence> ||
                std::is_same_v<T, PrecedenceChain21> ||
                std::is_same_v<T, PrecedenceChain12>;
            if constexpr (std::is_same_v<T, Existence>) {
                return PatternCell::Existence;
            } else if constexpr (k_precedence) {
                return PatternCell::Precedence;
            } else if constexpr (k_response) {
                return PatternCell::Response;
            } else {
                return PatternCell::Invariant;
            }
        },
        pattern);
}

bool pattern_implies(const Pattern& stronger, const Pattern& weaker,
                     ScopeClass in_class) {
    if (stronger.index() == weaker.index()) {
        return !pattern_count(stronger).has_value() ||
               count_implies(stronger, weaker);
    }
    return cross_pattern_implies(stronger, weaker, in_class);
}

bool scope_implies(PspScopeKind stronger, PspScopeKind weaker,
                   PatternCell cell) {
    using K = PspScopeKind;
    if (stronger == weaker) {
        return true;
    }
    // After-until opens a scope wherever between does, and closes it no
    // later, in every cell.
    if (stronger == K::AfterUntil && weaker == K::Between) {
        return true;
    }
    switch (cell) {
        case PatternCell::Invariant:
            // A safety body holds on every suffix of a scope it holds on, so
            // a scope inside another is implied by it: globally contains
            // every scope, and after the first Q every after-until and
            // between scope.
            return stronger == K::Globally ||
                   (stronger == K::After &&
                    (weaker == K::AfterUntil || weaker == K::Between));
        case PatternCell::Existence:
            return false;
        case PatternCell::Precedence:
            return stronger == K::Globally && weaker == K::Before;
        case PatternCell::Response:
            return stronger == K::Globally && weaker == K::After;
    }
    assert(false);
    __builtin_unreachable();
}

std::optional<Polarity> field_polarity(FormulaField field,
                                       const Pattern& pattern,
                                       PspScopeKind scope) {
    switch (field) {
        case FormulaField::P:
            if (!pattern_uses_p(pattern)) {
                return std::nullopt;
            }
            return p_has_no_polarity(pattern) ? Polarity::None
                                              : Polarity::Antitone;
        case FormulaField::S:
            if (!pattern_uses_s(pattern)) {
                return std::nullopt;
            }
            return Polarity::Monotone;
        case FormulaField::Q:
            if (!scope_uses_q(scope)) {
                return std::nullopt;
            }
            // After opens at the first Q, so a body read from there on is
            // antitone in Q only where it holds on every suffix.
            return scope == PspScopeKind::After &&
                           (pattern_cell(pattern) == PatternCell::Existence ||
                            pattern_cell(pattern) == PatternCell::Precedence)
                       ? Polarity::None
                       : Polarity::Antitone;
        case FormulaField::R:
            if (!scope_uses_r(scope)) {
                return std::nullopt;
            }
            if (scope == PspScopeKind::AfterUntil) {
                return pattern_cell(pattern) == PatternCell::Existence ||
                               pattern_cell(pattern) == PatternCell::Response
                           ? Polarity::None
                           : Polarity::Monotone;
            }
            return scope == PspScopeKind::Before && holds<Existence>(pattern)
                       ? Polarity::Antitone
                       : Polarity::None;
        case FormulaField::T:
        case FormulaField::Z:
            return chain_field_polarity(field, pattern);
    }
    assert(false);
    __builtin_unreachable();
}

bool requirement_implies(const Requirement& stronger,
                         const Requirement& weaker) {
    if (stronger.m_ltl == weaker.m_ltl) {
        return true;
    }
    if (stronger.is_fixed() || weaker.is_fixed()) {
        return false;
    }
    return RuleSearch(stronger, weaker).reaches_dest();
}

std::unordered_set<std::string> live_lowerings(
    const std::vector<Requirement>& reqs) {
    std::unordered_set<std::string> lowerings;
    for (const Requirement& req : reqs) {
        if (!req.m_removed) {
            lowerings.insert(req.m_ltl);
        }
    }
    return lowerings;
}

bool spec_implies_by_rule(
    const Specification& from, const Specification& dest,
    const std::unordered_set<std::string>& from_guarantees,
    const std::unordered_set<std::string>& dest_assumptions,
    const RequirementImplication& implies) {
    for (std::size_t slot = 0; slot < from.m_assumptions.size(); ++slot) {
        const Requirement& req = from.m_assumptions[slot];
        if (!req.m_removed &&
            rule_cover(req, slot, dest.m_assumptions, dest_assumptions,
                       implies) == Cover::None) {
            return false;
        }
    }
    for (std::size_t slot = 0; slot < dest.m_guarantees.size(); ++slot) {
        const Requirement& req = dest.m_guarantees[slot];
        if (!req.m_removed &&
            rule_cover(req, slot, from.m_guarantees, from_guarantees,
                       implies) == Cover::None) {
            return false;
        }
    }
    return true;
}

bool spec_implies_by_rule(const Specification& from,
                          const Specification& dest) {
    return spec_implies_by_rule(from, dest, live_lowerings(from.m_guarantees),
                                live_lowerings(dest.m_assumptions),
                                requirement_implies);
}

std::optional<Specification> residual_destination(const Specification& from,
                                                  const Specification& dest) {
    const std::unordered_set<std::string> dest_assumptions =
        live_lowerings(dest.m_assumptions);
    for (std::size_t slot = 0; slot < from.m_assumptions.size(); ++slot) {
        const Requirement& req = from.m_assumptions[slot];
        if (!req.m_removed &&
            rule_cover(req, slot, dest.m_assumptions, dest_assumptions,
                       requirement_implies) == Cover::None) {
            return std::nullopt;
        }
    }
    const std::unordered_set<std::string> from_guarantees =
        live_lowerings(from.m_guarantees);
    Specification residual = dest;
    bool dropped = false;
    for (std::size_t slot = 0; slot < residual.m_guarantees.size(); ++slot) {
        Requirement& req = residual.m_guarantees[slot];
        if (!req.m_removed &&
            rule_cover(req, slot, from.m_guarantees, from_guarantees,
                       requirement_implies) != Cover::None) {
            req.m_removed = true;
            dropped = true;
        }
    }
    if (!dropped) {
        return std::nullopt;
    }
    return residual;
}

std::vector<std::string> uncovered_lowerings(
    const std::vector<Requirement>& weaker,
    const std::vector<Requirement>& stronger, bool& dropped) {
    const std::unordered_set<std::string> pool = live_lowerings(stronger);
    std::vector<std::string> open;
    for (std::size_t slot = 0; slot < weaker.size(); ++slot) {
        const Requirement& req = weaker[slot];
        if (req.m_removed) {
            continue;
        }
        if (rule_cover(req, slot, stronger, pool, requirement_implies) !=
            Cover::None) {
            dropped = true;
        } else {
            open.push_back(req.m_ltl);
        }
    }
    return open;
}

}  // namespace psp
