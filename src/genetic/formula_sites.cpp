#include "genetic/formula_sites.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include "genetic/monotone.hpp"
#include "prop_formula.hpp"

namespace {

// As in src/genetic/monotone.cpp: whether a stronger subformula makes the
// whole stronger (Positive), weaker (Negative), or neither in general.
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
            return {polarity, polarity};
    }
}

// A subformula position: the child taken at each node from the root, 0 for a
// unary child or a left operand and 1 for a right operand.
using Path = std::vector<std::uint8_t>;

// One paired position where the two formulae differ, the root first.
struct Site {
    Path m_path;
    Formula m_current;
    Formula m_original;
    Polarity m_polarity = Polarity::Positive;
};

void collect_sites(const Formula& current, const Formula& original,
                   Polarity polarity, Path& path, std::vector<Site>& sites) {
    if (current == original) {
        return;
    }
    sites.push_back({path, current, original, polarity});
    if (current.kind() != original.kind()) {
        return;
    }
    const auto polarities = child_polarities(current.kind(), polarity);
    if (const auto child = current.unary_child()) {
        const auto other = original.unary_child();
        assert(other.has_value());
        path.push_back(0);
        collect_sites(*child, *other, polarities.first, path, sites);
        path.pop_back();
        return;
    }
    if (const auto children = current.binary_children()) {
        const auto others = original.binary_children();
        assert(others.has_value());
        path.push_back(0);
        collect_sites(children->first, others->first, polarities.first, path,
                      sites);
        path.back() = 1;
        collect_sites(children->second, others->second, polarities.second, path,
                      sites);
        path.pop_back();
    }
}

Formula replace_at(const Formula& formula, const Path& path, std::size_t depth,
                   const Formula& replacement) {
    if (depth == path.size()) {
        return replacement;
    }
    if (const auto child = formula.unary_child()) {
        return Formula::make_unary(
            formula.kind(), replace_at(*child, path, depth + 1, replacement));
    }
    const auto children = formula.binary_children();
    assert(children.has_value());
    if (path[depth] == 0) {
        return Formula::make_binary(
            formula.kind(),
            replace_at(children->first, path, depth + 1, replacement),
            children->second);
    }
    return Formula::make_binary(
        formula.kind(), children->first,
        replace_at(children->second, path, depth + 1, replacement));
}

void flatten(const Formula& formula, Formula::Kind kind,
             std::vector<Formula>& out) {
    if (formula.kind() == kind) {
        const auto children = formula.binary_children();
        assert(children.has_value());
        flatten(children->first, kind, out);
        flatten(children->second, kind, out);
        return;
    }
    out.push_back(formula);
}

bool holds(const std::optional<bool>& answer) { return answer == true; }
bool fails(const std::optional<bool>& answer) { return answer == false; }

class Candidates {
   public:
    Candidates(const Formula& current, const Formula& original,
               MonotoneDirection direction, const FormulaImplication& implies)
        : m_current(current),
          m_original(original),
          m_strengthen(direction == MonotoneDirection::Strengthen),
          m_implies(implies),
          m_join(Formula::make_binary(
              m_strengthen ? Formula::Kind::And : Formula::Kind::Or, current,
              original)) {}

    // Keeps @p candidate where every check its construction does not settle
    // passes.
    void offer(const Formula& candidate, bool directed, bool bounded) {
        if (candidate == m_current || !m_seen.insert(candidate).second) {
            return;
        }
        // Under Strengthen: r -> c, not c -> r, j -> r, not r -> o.
        const Formula& lower = m_strengthen ? candidate : m_current;
        const Formula& upper = m_strengthen ? m_current : candidate;
        if (!directed && !holds(m_implies(lower, upper))) {
            return;
        }
        if (!fails(m_implies(upper, lower))) {
            return;
        }
        if (!bounded && !(m_strengthen ? holds(m_implies(m_join, candidate))
                                       : holds(m_implies(candidate, m_join)))) {
            return;
        }
        if (!(m_strengthen ? fails(m_implies(candidate, m_original))
                           : fails(m_implies(m_original, candidate)))) {
            return;
        }
        m_out.push_back(candidate);
    }

    // @p site combined with @p other under @p conjoin, or the simpler of the
    // two where one is proved to imply the other; nothing where the result
    // would be @p site itself.
    std::optional<Formula> combine(const Formula& site, const Formula& other,
                                   bool conjoin) const {
        const Formula& stronger_if = conjoin ? other : site;
        const Formula& weaker_if = conjoin ? site : other;
        if (holds(m_implies(weaker_if, stronger_if))) {
            return std::nullopt;
        }
        if (holds(m_implies(stronger_if, weaker_if))) {
            return other;
        }
        return Formula::make_binary(
            conjoin ? Formula::Kind::And : Formula::Kind::Or, site, other);
    }

    [[nodiscard]] bool strengthen() const { return m_strengthen; }

    std::vector<Formula> take() { return std::move(m_out); }

   private:
    const Formula& m_current;
    const Formula& m_original;
    bool m_strengthen;
    const FormulaImplication& m_implies;
    Formula m_join;
    std::unordered_set<Formula, std::hash<Formula>> m_seen;
    std::vector<Formula> m_out;
};

// Whether a stronger @p site moves the whole formula in @p out's direction.
bool strengthens_with(const Site& site, const Candidates& out) {
    return (site.m_polarity == Polarity::Positive) == out.strengthen();
}

// Group 1: each differing site below the root reverted. The root's revert is
// the whole-field step itself.
void offer_reverts(const Formula& current, const std::vector<Site>& sites,
                   Candidates& out) {
    for (const Site& site : sites) {
        if (!site.m_path.empty()) {
            out.offer(replace_at(current, site.m_path, 0, site.m_original),
                      false, false);
        }
    }
}

// @p operands without the one at @p skip, folded under @p connective.
Formula without_operand(const std::vector<Formula>& operands, std::size_t skip,
                        Formula::Kind connective) {
    std::optional<Formula> rest;
    for (std::size_t idx = 0; idx < operands.size(); ++idx) {
        if (idx != skip) {
            rest = rest.has_value()
                       ? Formula::make_binary(connective, *rest, operands[idx])
                       : operands[idx];
        }
    }
    assert(rest.has_value());
    return *rest;
}

// Group 2: an operand dropped from a disjunction a stronger site strengthens,
// or from a conjunction a weaker one weakens, which undoes an added operand.
void offer_drops(const Formula& current, const std::vector<Site>& sites,
                 Candidates& out) {
    for (const Site& site : sites) {
        if (site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const Formula::Kind drop_from = strengthens_with(site, out)
                                            ? Formula::Kind::Or
                                            : Formula::Kind::And;
        std::vector<Formula> operands;
        flatten(site.m_current, drop_from, operands);
        for (std::size_t skip = 0;
             operands.size() > 1 && skip < operands.size(); ++skip) {
            out.offer(replace_at(current, site.m_path, 0,
                                 without_operand(operands, skip, drop_from)),
                      true, false);
        }
    }
}

// Group 3: each differing site below the root combined with the original's.
void offer_combinations(const Formula& current, const std::vector<Site>& sites,
                        Candidates& out) {
    for (const Site& site : sites) {
        if (site.m_path.empty() || site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const std::optional<Formula> combined = out.combine(
            site.m_current, site.m_original, strengthens_with(site, out));
        if (combined.has_value()) {
            out.offer(replace_at(current, site.m_path, 0, *combined), true,
                      false);
        }
    }
}

// Group 4: each differing site combined with each top-level operand of the
// original's subtree that it lacks. At the root the result is short of the
// whole-field combination by construction; below it, the check settles that.
void offer_pieces(const Formula& current, const std::vector<Site>& sites,
                  Candidates& out) {
    for (const Site& site : sites) {
        if (site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const Formula::Kind connective = strengthens_with(site, out)
                                             ? Formula::Kind::And
                                             : Formula::Kind::Or;
        std::vector<Formula> pieces;
        flatten(site.m_original, connective, pieces);
        if (pieces.size() < 2) {
            continue;
        }
        std::vector<Formula> own;
        flatten(site.m_current, connective, own);
        const std::unordered_set<Formula, std::hash<Formula>> present(
            own.begin(), own.end());
        for (const Formula& piece : pieces) {
            if (present.count(piece) == 0) {
                out.offer(replace_at(current, site.m_path, 0,
                                     Formula::make_binary(
                                         connective, site.m_current, piece)),
                          true, site.m_path.empty());
            }
        }
    }
}

}  // namespace

std::vector<Formula> formula_site_candidates(
    const Formula& current, const Formula& original,
    MonotoneDirection direction, const FormulaImplication& implies) {
    if (current == original) {
        return {};
    }
    Candidates out(current, original, direction, implies);
    std::vector<Site> sites;
    Path path;
    collect_sites(current, original, Polarity::Positive, path, sites);
    offer_reverts(current, sites, out);
    offer_drops(current, sites, out);
    offer_combinations(current, sites, out);
    offer_pieces(current, sites, out);
    return out.take();
}
