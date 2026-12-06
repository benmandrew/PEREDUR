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

constexpr std::size_t k_no_parent = static_cast<std::size_t>(-1);

// One paired position where the two formulae differ, the root first. The
// parent of a site below the root differs too, so it is a site as well.
struct Site {
    Path m_path;
    Formula m_current;
    Formula m_original;
    Polarity m_polarity = Polarity::Positive;
    // Index in the site list of the parent, k_no_parent at the root.
    std::size_t m_parent = k_no_parent;
    // The other child of a binary parent, in the current formula.
    std::optional<Formula> m_sibling;
};

void collect_sites(const Formula& current, const Formula& original,
                   Polarity polarity, Path& path, std::size_t parent,
                   const std::optional<Formula>& sibling,
                   std::vector<Site>& sites) {
    if (current == original) {
        return;
    }
    const std::size_t self = sites.size();
    sites.push_back({path, current, original, polarity, parent, sibling});
    if (current.kind() != original.kind()) {
        return;
    }
    const auto polarities = child_polarities(current.kind(), polarity);
    if (const auto child = current.unary_child()) {
        const auto other = original.unary_child();
        assert(other.has_value());
        path.push_back(0);
        collect_sites(*child, *other, polarities.first, path, self,
                      std::nullopt, sites);
        path.pop_back();
        return;
    }
    if (const auto children = current.binary_children()) {
        const auto others = original.binary_children();
        assert(others.has_value());
        path.push_back(0);
        collect_sites(children->first, others->first, polarities.first, path,
                      self, children->second, sites);
        path.back() = 1;
        collect_sites(children->second, others->second, polarities.second, path,
                      self, children->first, sites);
        path.pop_back();
    }
}

// The current formula with the subtree at site @p site replaced by the one
// operand @p emit pushes, built on one arena in time linear in the result.
// Each level above the site is rebuilt from the sibling its child site keeps,
// where nested make_binary calls would copy every level once per level.
template <typename Emit>
Formula replace_at(const std::vector<Site>& sites, std::size_t site,
                   const Emit& emit) {
    // The site and its ancestors below the root, deepest first.
    std::vector<std::size_t> chain;
    for (std::size_t at = site; sites[at].m_parent != k_no_parent;
         at = sites[at].m_parent) {
        chain.push_back(at);
    }
    Formula::Builder out;
    // Left operands wait below the path's operand, outermost first.
    for (auto link = chain.rbegin(); link != chain.rend(); ++link) {
        const Site& child = sites[*link];
        if (child.m_sibling.has_value() && child.m_path.back() == 1) {
            out.push(*child.m_sibling);
        }
    }
    emit(out);
    for (const std::size_t link : chain) {
        const Site& child = sites[link];
        const Formula::Kind kind = sites[child.m_parent].m_current.kind();
        if (!child.m_sibling.has_value()) {
            out.unary(kind);
            continue;
        }
        if (child.m_path.back() == 0) {
            out.push(*child.m_sibling);
        }
        out.binary(kind);
    }
    return out.pop();
}

Formula replace_at(const std::vector<Site>& sites, std::size_t site,
                   const Formula& replacement) {
    return replace_at(sites, site, [&replacement](Formula::Builder& out) {
        out.push(replacement);
    });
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
void offer_reverts(const std::vector<Site>& sites, Candidates& out) {
    for (std::size_t idx = 0; idx < sites.size(); ++idx) {
        if (!sites[idx].m_path.empty()) {
            out.offer(replace_at(sites, idx, sites[idx].m_original), false,
                      false);
        }
    }
}

// Pushes @p operands without the one at @p skip, folded to the left under
// @p connective.
void push_without_operand(const std::vector<Formula>& operands,
                          std::size_t skip, Formula::Kind connective,
                          Formula::Builder& out) {
    bool first = true;
    for (std::size_t idx = 0; idx < operands.size(); ++idx) {
        if (idx == skip) {
            continue;
        }
        out.push(operands[idx]);
        if (!first) {
            out.binary(connective);
        }
        first = false;
    }
    assert(!first);
}

// Group 2: an operand dropped from a disjunction a stronger site strengthens,
// or from a conjunction a weaker one weakens, which undoes an added operand.
void offer_drops(const std::vector<Site>& sites, Candidates& out) {
    for (std::size_t idx = 0; idx < sites.size(); ++idx) {
        const Site& site = sites[idx];
        if (site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const Formula::Kind drop_from = strengthens_with(site, out)
                                            ? Formula::Kind::Or
                                            : Formula::Kind::And;
        const std::vector<Formula> operands =
            site.m_current.chain_operands(drop_from);
        for (std::size_t skip = 0;
             operands.size() > 1 && skip < operands.size(); ++skip) {
            out.offer(replace_at(sites, idx,
                                 [&](Formula::Builder& builder) {
                                     push_without_operand(operands, skip,
                                                          drop_from, builder);
                                 }),
                      true, false);
        }
    }
}

// Group 3: each differing site below the root combined with the original's.
void offer_combinations(const std::vector<Site>& sites, Candidates& out) {
    for (std::size_t idx = 0; idx < sites.size(); ++idx) {
        const Site& site = sites[idx];
        if (site.m_path.empty() || site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const std::optional<Formula> combined = out.combine(
            site.m_current, site.m_original, strengthens_with(site, out));
        if (combined.has_value()) {
            out.offer(replace_at(sites, idx, *combined), true, false);
        }
    }
}

// Group 4: each differing site combined with each top-level operand of the
// original's subtree that it lacks. At the root the result is short of the
// whole-field combination by construction; below it, the check settles that.
void offer_pieces(const std::vector<Site>& sites, Candidates& out) {
    for (std::size_t idx = 0; idx < sites.size(); ++idx) {
        const Site& site = sites[idx];
        if (site.m_polarity == Polarity::Indeterminate) {
            continue;
        }
        const Formula::Kind connective = strengthens_with(site, out)
                                             ? Formula::Kind::And
                                             : Formula::Kind::Or;
        const std::vector<Formula> pieces =
            site.m_original.chain_operands(connective);
        if (pieces.size() < 2) {
            continue;
        }
        const std::vector<Formula> own =
            site.m_current.chain_operands(connective);
        const std::unordered_set<Formula, std::hash<Formula>> present(
            own.begin(), own.end());
        for (const Formula& piece : pieces) {
            if (present.count(piece) == 0) {
                out.offer(replace_at(sites, idx,
                                     [&](Formula::Builder& builder) {
                                         builder.push(site.m_current);
                                         builder.push(piece);
                                         builder.binary(connective);
                                     }),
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
    collect_sites(current, original, Polarity::Positive, path, k_no_parent,
                  std::nullopt, sites);
    offer_reverts(sites, out);
    offer_drops(sites, out);
    offer_combinations(sites, out);
    offer_pieces(sites, out);
    return out.take();
}
