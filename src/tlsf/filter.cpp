#include "tlsf/filter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "filter/implication.hpp"
#include "filter/implication_check.hpp"
#include "genetic/generation.hpp"
#include "prop_formula.hpp"
#include "runner/black.hpp"
#include "thread_pool.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"

namespace {

// A live system conjunct to test for vacuity: its section (0 PRESET, 1 ASSERT,
// 2 GUARANTEE) and its entry.
struct SystemConjunct {
    std::size_t m_section;
    const tlsf::SectionEntry* m_entry;
};

// The live conjuncts of PRESET, ASSERT and GUARANTEE, in that order.
std::vector<SystemConjunct> system_conjuncts(const tlsf::Specification& spec) {
    std::vector<SystemConjunct> conjuncts;
    const std::array<const tlsf::Section*, 3> sections =
        tlsf::guarantee_sections_of(spec);
    for (std::size_t section = 0; section < sections.size(); ++section) {
        for (const tlsf::SectionEntry& entry : *sections[section]) {
            // A deleted conjunct is not a guarantee: it must not be able to
            // make the specification read as vacuously satisfied.
            if (!entry.m_removed) {
                conjuncts.push_back({section, &entry});
            }
        }
    }
    return conjuncts;
}

// Whether @p holds settles the specification as vacuous on some conjunct of
// @p conjuncts. A conjunct that stands alone does so by holding; the parts of
// one group (tlsf::SectionEntry::m_group) only when every live part holds,
// since one part of a constraint can be redundant while the constraint is not.
// The tests run in order and stop at the first answer, so a specification
// without groups asks the queries it asked before groups existed.
template <typename Holds>
bool any_settles(const std::vector<SystemConjunct>& conjuncts, Holds holds) {
    std::vector<std::uint32_t> asked;
    for (const SystemConjunct& conjunct : conjuncts) {
        const std::uint32_t group = conjunct.m_entry->m_group;
        if (group == 0) {
            if (holds(conjunct)) {
                return true;
            }
            continue;
        }
        if (std::find(asked.begin(), asked.end(), group) != asked.end()) {
            continue;
        }
        asked.push_back(group);
        const bool all = std::all_of(
            conjuncts.begin(), conjuncts.end(),
            [group, &holds](const SystemConjunct& part) {
                return part.m_entry->m_group != group || holds(part);
            });
        if (all) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool tlsf_is_trivially_vacuous(const tlsf::Specification& spec) {
    // A deleted conjunct is exempt: its residual content is not part of the
    // specification, so it must not make one read as vacuous.
    auto any_atom = [](const tlsf::Section& section, const char* atom) {
        return std::any_of(section.begin(), section.end(),
                           [atom](const tlsf::SectionEntry& entry) {
                               return !entry.m_removed &&
                                      entry.m_formula.atom_name() == atom;
                           });
    };
    if (any_atom(spec.m_initially, "false") ||
        any_atom(spec.m_require, "false") || any_atom(spec.m_assume, "false")) {
        return true;
    }
    return any_settles(
        system_conjuncts(spec), [](const SystemConjunct& conjunct) {
            return conjunct.m_entry->m_formula.atom_name() == "true";
        });
}

bool tlsf_has_unsatisfiable_assumptions(const tlsf::Specification& spec,
                                        SatisfiabilityChecker& checker) {
    const bool no_assumptions = tlsf::count_live(spec.m_initially) == 0 &&
                                tlsf::count_live(spec.m_require) == 0 &&
                                tlsf::count_live(spec.m_assume) == 0;
    if (no_assumptions) {
        return false;
    }
    // Timeout: treat as satisfiable. Dropping on an unknown answer would make
    // the verdict depend on machine load.
    return !checker.check_satisfiability(spec.assumption_ltl()).value_or(true);
}

bool tlsf_has_valid_guarantee(const tlsf::Specification& spec,
                              SatisfiabilityChecker& checker) {
    // ASSERT is G-wrapped by the lowering, but `G psi` is valid exactly when
    // psi is, so the raw formula is the query either way -- and the smaller
    // one.
    return any_settles(
        system_conjuncts(spec), [&checker](const SystemConjunct& conjunct) {
            // Keyed on the negated formula alone, so the cache hits across
            // candidates and generations rather than once per guarantee side.
            const std::optional<bool> falsifiable =
                checker.check_satisfiability(
                    "!(" + conjunct.m_entry->m_formula.to_string() + ")");
            // Timeout: treat as falsifiable, as the assumption check treats an
            // unknown answer as satisfiable. A non-answer never drops a
            // candidate.
            return !falsifiable.value_or(true);
        });
}

bool tlsf_is_vacuous(const tlsf::Specification& spec,
                     SatisfiabilityChecker& checker) {
    return tlsf_is_trivially_vacuous(spec) ||
           tlsf_has_valid_guarantee(spec, checker) ||
           tlsf_has_unsatisfiable_assumptions(spec, checker);
}

namespace {

std::vector<std::string> sorted_live(const tlsf::Section& section) {
    std::vector<std::string> rendered;
    for (const Formula& formula : tlsf::live_formulae(section)) {
        rendered.push_back(formula.to_string());
    }
    std::sort(rendered.begin(), rendered.end());
    return rendered;
}

// Whether @p stronger covers @p conjunct, the live entry of the weaker
// section in @p slot: by a live entry rendered the same (@p carried, from
// sorted_live), or by one that formula_implies_syntactically proves implies
// it, the entry in the same slot asked first. Only the rule's covers are
// counted, in ImplicationFilterStats::n_rule_covered.
bool covered(const tlsf::Section& stronger,
             const std::vector<std::string>& carried, std::size_t slot,
             const Formula& conjunct) {
    if (std::binary_search(carried.begin(), carried.end(),
                           conjunct.to_string())) {
        return true;
    }
    const auto proves = [&conjunct](const tlsf::SectionEntry& entry) {
        return !entry.m_removed &&
               tlsf::formula_implies_syntactically(entry.m_formula, conjunct);
    };
    bool proved = slot < stronger.size() && proves(stronger[slot]);
    for (std::size_t idx = 0; !proved && idx < stronger.size(); ++idx) {
        proved = idx != slot && proves(stronger[idx]);
    }
    if (proved) {
        ImplicationFilterStats::n_rule_covered.fetch_add(
            1, std::memory_order_relaxed);
    }
    return proved;
}

// Marks removed each live conjunct of @p dest that @p from covers, and
// reports whether it marked any.
bool drop_covered(const tlsf::Section& from, tlsf::Section& dest) {
    const std::vector<std::string> carried = sorted_live(from);
    bool dropped = false;
    for (std::size_t slot = 0; slot < dest.size(); ++slot) {
        tlsf::SectionEntry& entry = dest[slot];
        if (!entry.m_removed && covered(from, carried, slot, entry.m_formula)) {
            entry.m_removed = true;
            dropped = true;
        }
    }
    return dropped;
}

}  // namespace

std::optional<tlsf::Specification> tlsf_residual_destination(
    const tlsf::Specification& from, const tlsf::Specification& dest) {
    if (from.m_semantics != dest.m_semantics ||
        sorted_live(from.m_initially) != sorted_live(dest.m_initially) ||
        sorted_live(from.m_require) != sorted_live(dest.m_require) ||
        sorted_live(from.m_assume) != sorted_live(dest.m_assume)) {
        return std::nullopt;
    }
    tlsf::Specification residual = dest;
    // Each call runs, not just the first to drop something.
    const bool dropped_preset = drop_covered(from.m_preset, residual.m_preset);
    const bool dropped_assert = drop_covered(from.m_assert, residual.m_assert);
    const bool dropped_guarantee =
        drop_covered(from.m_guarantee, residual.m_guarantee);
    if (!dropped_preset && !dropped_assert && !dropped_guarantee) {
        return std::nullopt;
    }
    return residual;
}

std::optional<bool> tlsf_spec_implies(const tlsf::Specification& from,
                                      const tlsf::Specification& dest,
                                      SatisfiabilityChecker& checker) {
    if (from == dest) {
        return true;
    }
    const std::optional<tlsf::Specification> residual =
        tlsf_residual_destination(from, dest);
    if (residual.has_value() && tlsf::count_live(residual->m_preset) == 0 &&
        tlsf::count_live(residual->m_assert) == 0 &&
        tlsf::count_live(residual->m_guarantee) == 0) {
        ImplicationFilterStats::n_residual_settled.fetch_add(
            1, std::memory_order_relaxed);
        return true;
    }
    if (residual.has_value()) {
        ImplicationFilterStats::n_residual_queries.fetch_add(
            1, std::memory_order_relaxed);
    }
    const tlsf::Specification& target = residual.has_value() ? *residual : dest;
    const std::optional<bool> sat = implication_query(
        checker, "(" + from.to_ltl() + ") & !(" + target.to_ltl() + ")");
    if (!sat.has_value()) {
        // Counted as the FRETISH spec_implies counts it, so the implication
        // report's timeout figure covers both paths.
        ImplicationFilterStats::n_timeouts.fetch_add(1,
                                                     std::memory_order_relaxed);
        return std::nullopt;
    }
    return !sat.value();
}

namespace {

// The rendered live conjuncts of @p section.
std::vector<std::string> live_strings(const tlsf::Section& section) {
    std::vector<std::string> rendered;
    for (const Formula& formula : tlsf::live_formulae(section)) {
        rendered.push_back(formula.to_string());
    }
    return rendered;
}

// One section's query: @p stronger's conjunction against @p weaker's live
// conjuncts that @p stronger does not cover. Sets @p dropped where one was
// covered.
SideImplication section_side(const tlsf::Section& stronger,
                             const tlsf::Section& weaker, bool& dropped) {
    const std::vector<std::string> carried = sorted_live(stronger);
    std::vector<std::string> open;
    for (std::size_t slot = 0; slot < weaker.size(); ++slot) {
        const tlsf::SectionEntry& entry = weaker[slot];
        if (entry.m_removed) {
            continue;
        }
        if (covered(stronger, carried, slot, entry.m_formula)) {
            dropped = true;
        } else {
            open.push_back(entry.m_formula.to_string());
        }
    }
    return {side_conjunction(live_strings(stronger)),
            open.empty() ? std::string{} : side_conjunction(open)};
}

}  // namespace

std::optional<bool> tlsf_spec_implies(const tlsf::Specification& from,
                                      const tlsf::Specification& dest,
                                      SatisfiabilityChecker& checker,
                                      ImplicationOrder order) {
    if (order == ImplicationOrder::Implication) {
        return tlsf_spec_implies(from, dest, checker);
    }
    if (from == dest) {
        return true;
    }
    if (from.m_semantics != dest.m_semantics) {
        return false;
    }
    bool dropped = false;
    std::vector<SideImplication> sides;
    sides.reserve(6);
    const std::array<const tlsf::Section*, 3> from_env =
        tlsf::assumption_sections_of(from);
    const std::array<const tlsf::Section*, 3> dest_env =
        tlsf::assumption_sections_of(dest);
    for (std::size_t idx = 0; idx < from_env.size(); ++idx) {
        sides.push_back(section_side(*dest_env[idx], *from_env[idx], dropped));
    }
    const std::array<const tlsf::Section*, 3> from_sys =
        tlsf::guarantee_sections_of(from);
    const std::array<const tlsf::Section*, 3> dest_sys =
        tlsf::guarantee_sections_of(dest);
    for (std::size_t idx = 0; idx < from_sys.size(); ++idx) {
        sides.push_back(section_side(*from_sys[idx], *dest_sys[idx], dropped));
    }
    const bool settled = std::all_of(
        sides.begin(), sides.end(),
        [](const SideImplication& side) { return side.weaker.empty(); });
    if (settled) {
        ImplicationFilterStats::n_residual_settled.fetch_add(
            1, std::memory_order_relaxed);
        return true;
    }
    if (dropped) {
        ImplicationFilterStats::n_residual_queries.fetch_add(
            1, std::memory_order_relaxed);
    }
    return sides_imply(checker, sides);
}

bool tlsf_has_guarantee_valid_under_assumptions(
    const tlsf::Specification& spec, SatisfiabilityChecker& checker) {
    const std::vector<std::string> initially = live_strings(spec.m_initially);
    const std::vector<std::string> require = live_strings(spec.m_require);
    const std::vector<std::string> assume = live_strings(spec.m_assume);
    const bool strict = spec.m_semantics == tlsf::Semantics::MealyStrict ||
                        spec.m_semantics == tlsf::Semantics::MooreStrict;

    // The premise of the consequent, `θ_e & G ψ_e & φ_e`, as conjuncts.
    std::vector<std::string> premise = initially;
    if (!require.empty()) {
        premise.push_back("G(" + side_conjunction(require) + ")");
    }
    premise.insert(premise.end(), assume.begin(), assume.end());

    // Whether @p term holds wherever @p context does. A term with an empty
    // context is plain validity, left to tlsf_has_valid_guarantee.
    const auto valid_under = [&checker](const std::vector<std::string>& context,
                                        const std::string& term) {
        const std::optional<bool> falsifiable = checker.check_satisfiability(
            side_conjunction(context) + " & !(" + term + ")");
        return !falsifiable.value_or(true);
    };

    // A strict ASSERT conjunct depends on REQUIRE through its guard even
    // under an empty INITIALLY. With REQUIRE empty the guard is `W !true`,
    // which is `G`, and the conjunct depends on INITIALLY alone.
    const bool assert_has_context =
        strict ? !initially.empty() || !require.empty() : !premise.empty();
    const auto holds = [&](const SystemConjunct& conjunct) {
        const std::string term = conjunct.m_entry->m_formula.to_string();
        switch (conjunct.m_section) {
            case 0:
                if (!initially.empty()) {
                    return valid_under(initially, term);
                }
                break;
            case 1:
                if (assert_has_context) {
                    return strict ? valid_under(initially,
                                                "(" + term + ") W !(" +
                                                    side_conjunction(require) +
                                                    ")")
                                  : valid_under(premise, "G(" + term + ")");
                }
                break;
            default:
                if (!premise.empty()) {
                    return valid_under(premise, term);
                }
                break;
        }
        // No context. Standing alone, the conjunct is left to
        // tlsf_has_valid_guarantee; as part of a group it is asked here, as
        // plain validity, so that the group is judged whole.
        if (conjunct.m_entry->m_group == 0) {
            return false;
        }
        return !checker.check_satisfiability("!(" + term + ")").value_or(true);
    };
    return any_settles(system_conjuncts(spec), holds);
}
