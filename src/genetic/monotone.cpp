#include "genetic/monotone.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "genetic/mutation.hpp"
#include "genetic/random_source.hpp"
#include "prop_formula.hpp"

namespace {

// Whether replacing a subformula by a logically weaker one weakens the whole
// formula (Positive) or strengthens it (Negative). Not flips the polarity, so
// does the antecedent of an Implies, and a child of an Iff has neither: a
// biconditional is monotone in nothing, so nothing can be said about which way
// the whole formula moves.
enum class Polarity : std::uint8_t { Positive, Negative, Indeterminate };

Polarity flip(Polarity polarity) {
    switch (polarity) {
        case Polarity::Positive:
            return Polarity::Negative;
        case Polarity::Negative:
            return Polarity::Positive;
        default:
            return Polarity::Indeterminate;
    }
}

// The polarity each child of a @p kind node occurs under, given the
// parent's.
std::pair<Polarity, Polarity> child_polarities(Formula::Kind kind,
                                               Polarity polarity) {
    switch (kind) {
        case Formula::Kind::Not:
            return {flip(polarity), flip(polarity)};
        case Formula::Kind::Implies:
            return {flip(polarity), polarity};
        case Formula::Kind::Iff:
            return {Polarity::Indeterminate, Polarity::Indeterminate};
        default:
            // And, Or, X, F, G, U, R and W are all monotone increasing in
            // every argument, so a child keeps its parent's polarity.
            return {polarity, polarity};
    }
}

// One monotone rewrite. Named for what it does to the node it fires at, which
// is the weakening direction under Positive polarity and the strengthening one
// under Negative; the caller resolves that before choosing.
enum class MonotoneRule : std::uint8_t {
    // φ → true, or φ → false.
    Constant,
    // a ∧ b → a, or a ∨ b → a.
    DropOperand,
    // φ → φ ∨ ℓ when weakening, φ → φ ∧ ℓ when strengthening.
    AddOperand,
    // G φ → F φ.
    GloballyToEventually,
    // G φ → G F φ.
    GloballyToInfinitelyOften,
    // F φ → G φ.
    EventuallyToGlobally,
    // φ U ψ → φ W ψ.
    UntilToWeakUntil,
    // φ W ψ → φ U ψ.
    WeakUntilToUntil,
    // a ↔ b → a → b, or b → a.
    IffToImplies,
    // φ R ψ → ψ.
    ReleaseToConsequent,
    // φ R ψ → G ψ.
    ReleaseToGlobally,
    // X φ → F φ.
    NextToEventually,
    // X φ → G φ.
    NextToGlobally,
    // a ↔ b → a ∧ b, or ¬a ∧ ¬b.
    IffToConjunction,
};

// The rules for Release, Next and a strengthened Iff, empty at every other
// kind.
//
// Release carried no monotone rule while its duals Until and WeakUntil each
// carry one, Next carried none, and Iff carried the weakening to one of its
// implications and nothing the other way — so at all three the whole monotone
// move was the rewrite to a constant, which guts the node. Each of the five
// below is a disjunct or an operand of the semantics it fires at:
// `φ R ψ ≡ G ψ | (ψ U (ψ ∧ φ))` gives both Release rules,
// `F φ ≡ φ | X φ | XX φ | …` and `G φ ≡ φ ∧ X G φ` give both Next rules, and
// `a ∧ b` and `¬a ∧ ¬b` each entail `a ↔ b`.
std::vector<MonotoneRule> extra_rules_at(const Formula& formula, bool weaken) {
    switch (formula.kind()) {
        case Formula::Kind::Release:
            return {weaken ? MonotoneRule::ReleaseToConsequent
                           : MonotoneRule::ReleaseToGlobally};
        case Formula::Kind::Next:
            return {weaken ? MonotoneRule::NextToEventually
                           : MonotoneRule::NextToGlobally};
        case Formula::Kind::Iff:
            if (weaken) {
                return {};
            }
            return {MonotoneRule::IffToConjunction};
        default:
            return {};
    }
}

// The rules that fire at @p formula's own kind. Constant is always one of
// them, so the list is never empty and every node is a site.
//
// Constant and AddOperand are the two rules sound at every node: `φ → true`
// and `φ → φ ∨ ℓ` weaken anything, `φ → false` and `φ → φ ∧ ℓ` strengthen
// anything. AddOperand was nonetheless offered at And and Or alone, which
// leaves an Atom with Constant as its only move — so the one rewrite that
// grows a literal into a disjunction is reachable only where a disjunction
// already stands, and gutting the node to `true` is the whole monotone menu
// at a literal. Every assumption-shaped ideal in the corpus is a disjunction
// built out of literals, and AuRUS reaches them because its FormulaWeakening
// applies `a → a | b` at a literal. So AddOperand is offered at every node,
// and extra_rules_at's rules follow the ones below.
std::vector<MonotoneRule> rules_at(const Formula& formula, bool weaken) {
    std::vector<MonotoneRule> rules = {MonotoneRule::Constant,
                                       MonotoneRule::AddOperand};
    switch (formula.kind()) {
        case Formula::Kind::And:
            if (weaken) {
                rules.push_back(MonotoneRule::DropOperand);
            }
            break;
        case Formula::Kind::Or:
            if (!weaken) {
                rules.push_back(MonotoneRule::DropOperand);
            }
            break;
        case Formula::Kind::Globally:
            if (weaken) {
                rules.push_back(MonotoneRule::GloballyToEventually);
                rules.push_back(MonotoneRule::GloballyToInfinitelyOften);
            }
            break;
        case Formula::Kind::Eventually:
            if (!weaken) {
                rules.push_back(MonotoneRule::EventuallyToGlobally);
            }
            break;
        case Formula::Kind::Until:
            if (weaken) {
                rules.push_back(MonotoneRule::UntilToWeakUntil);
            }
            break;
        case Formula::Kind::WeakUntil:
            if (!weaken) {
                rules.push_back(MonotoneRule::WeakUntilToUntil);
            }
            break;
        case Formula::Kind::Iff:
            if (weaken) {
                rules.push_back(MonotoneRule::IffToImplies);
            }
            break;
        default:
            break;
    }
    const std::vector<MonotoneRule> extra = extra_rules_at(formula, weaken);
    rules.insert(rules.end(), extra.begin(), extra.end());
    return rules;
}

// The operands of a node a rule fires at. Every rule is filed under the kind
// it applies to, so the shape is a precondition rather than a case to handle:
// there is no operand to return if the node has none, and rules_at is what
// keeps that from arising. The assert states it, and the suppression is on the
// access alone rather than on the file, since a second unchecked optional in
// either function should still be reported. test_monotone_rewrite_direction-
// _holds is what would catch a rule filed under the wrong kind.
Formula unary_operand(const Formula& formula) {
    const auto child = formula.unary_child();
    assert(child.has_value());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): precondition above.
    return *child;
}

std::pair<Formula, Formula> binary_operands(const Formula& formula) {
    const auto children = formula.binary_children();
    assert(children.has_value());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): precondition above.
    return *children;
}

Formula apply_monotone_rule(const Formula& formula, MonotoneRule rule,
                            bool weaken, const std::vector<std::string>& atoms,
                            const RandomSource& random_source) {
    switch (rule) {
        case MonotoneRule::Constant:
            return Formula::make_atom(weaken ? "true" : "false");
        case MonotoneRule::DropOperand: {
            const std::pair<Formula, Formula> operands =
                binary_operands(formula);
            return random_source.next_bool() ? operands.first : operands.second;
        }
        case MonotoneRule::AddOperand: {
            const Formula literal = draw_literal(atoms, random_source);
            // The connective comes from the direction, the node's own kind
            // saying nothing at an atom or a temporal node.
            return Formula::make_binary(
                weaken ? Formula::Kind::Or : Formula::Kind::And, formula,
                literal);
        }
        case MonotoneRule::GloballyToEventually:
            return Formula::make_unary(Formula::Kind::Eventually,
                                       unary_operand(formula));
        case MonotoneRule::GloballyToInfinitelyOften:
            return Formula::make_unary(Formula::Kind::Globally, formula);
        case MonotoneRule::EventuallyToGlobally:
            return Formula::make_unary(Formula::Kind::Globally,
                                       unary_operand(formula));
        case MonotoneRule::UntilToWeakUntil: {
            const std::pair<Formula, Formula> operands =
                binary_operands(formula);
            return Formula::make_binary(Formula::Kind::WeakUntil,
                                        operands.first, operands.second);
        }
        case MonotoneRule::WeakUntilToUntil: {
            const std::pair<Formula, Formula> operands =
                binary_operands(formula);
            return Formula::make_binary(Formula::Kind::Until, operands.first,
                                        operands.second);
        }
        case MonotoneRule::IffToImplies: {
            const std::pair<Formula, Formula> operands =
                binary_operands(formula);
            // Both directions of a biconditional are weakenings of it, so
            // which one is a further draw rather than a fixed choice.
            return random_source.next_bool()
                       ? Formula::make_binary(Formula::Kind::Implies,
                                              operands.first, operands.second)
                       : Formula::make_binary(Formula::Kind::Implies,
                                              operands.second, operands.first);
        }
        case MonotoneRule::ReleaseToConsequent:
            return binary_operands(formula).second;
        case MonotoneRule::ReleaseToGlobally:
            return Formula::make_unary(Formula::Kind::Globally,
                                       binary_operands(formula).second);
        case MonotoneRule::NextToEventually:
            return Formula::make_unary(Formula::Kind::Eventually,
                                       unary_operand(formula));
        case MonotoneRule::NextToGlobally:
            return Formula::make_unary(Formula::Kind::Globally,
                                       unary_operand(formula));
        case MonotoneRule::IffToConjunction: {
            const std::pair<Formula, Formula> operands =
                binary_operands(formula);
            // Both polarities of the agreement entail the biconditional, so
            // which one is a further draw, as IffToImplies draws between its
            // two directions.
            if (random_source.next_bool()) {
                return Formula::make_binary(Formula::Kind::And, operands.first,
                                            operands.second);
            }
            return Formula::make_binary(
                Formula::Kind::And,
                Formula::make_unary(Formula::Kind::Not, operands.first),
                Formula::make_unary(Formula::Kind::Not, operands.second));
        }
        default:
            assert(false);
            __builtin_unreachable();
    }
}

// Every node of @p formula in pre-order, with the polarity each occurs under.
// The site drawn is an index into this list. Walked on an explicit stack,
// right child pushed first so the left subtree is numbered first, as the
// recursion numbered it.
struct Site {
    Formula::Subtree m_node;
    Polarity m_polarity = Polarity::Positive;
};

std::vector<Site> collect_sites(const Formula& formula) {
    std::vector<Site> out;
    out.reserve(formula.n_subformulae());
    std::vector<Site> stack{{formula.root(), Polarity::Positive}};
    while (!stack.empty()) {
        const Site site = stack.back();
        stack.pop_back();
        out.push_back(site);
        const Formula::Kind kind = site.m_node.kind();
        if (kind == Formula::Kind::Atom) {
            continue;
        }
        const auto polarities = child_polarities(kind, site.m_polarity);
        if (kind == Formula::Kind::Not || kind == Formula::Kind::Next ||
            kind == Formula::Kind::Eventually ||
            kind == Formula::Kind::Globally) {
            stack.push_back({site.m_node.child(), polarities.first});
        } else {
            stack.push_back({site.m_node.right(), polarities.second});
            stack.push_back({site.m_node.left(), polarities.first});
        }
    }
    return out;
}

}  // namespace

// One rule is applied at the drawn site and the rest of the formula is kept,
// so the result is the formula with that one subtree replaced: the site is
// copied out once, and Formula::replace costs the formula's size, where
// rebuilding every node on the way down cost O(n * d).
Formula monotone_rewrite(const Formula& formula, MonotoneDirection direction,
                         const std::vector<std::string>& atoms,
                         const RandomSource& random_source) {
    assert(!atoms.empty());
    const std::vector<Site> all_sites = collect_sites(formula);
    std::vector<std::size_t> sites;
    for (std::size_t index = 0; index < all_sites.size(); ++index) {
        if (all_sites[index].m_polarity != Polarity::Indeterminate) {
            sites.push_back(index);
        }
    }
    if (sites.empty()) {
        // Only reachable when the root itself is indeterminate, which it never
        // is; a formula whose every node sits under a biconditional has no
        // monotone move and is returned as it stands.
        return formula;
    }
    const Site& target =
        all_sites[sites[random_source.next_index(sites.size())]];
    // A weaker subformula weakens the whole only where it occurs positively;
    // under a negation the dual rule is what moves the whole formula the way
    // the caller asked for.
    const bool weaken_here = (target.m_polarity == Polarity::Positive) ==
                             (direction == MonotoneDirection::Weaken);
    const Formula subtree = target.m_node.formula();
    const std::vector<MonotoneRule> rules = rules_at(subtree, weaken_here);
    const std::size_t choice = random_source.next_index(rules.size());
    return formula.replace(
        target.m_node, apply_monotone_rule(subtree, rules[choice], weaken_here,
                                           atoms, random_source));
}
