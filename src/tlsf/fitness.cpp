#include "tlsf/fitness.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "filter/well_separation.hpp"
#include "fitness/factory.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/status.hpp"
#include "guarantee_parts.hpp"
#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "tlsf/mucs.hpp"

namespace {

using tlsf::Section;
using tlsf::SectionEntry;

constexpr std::size_t k_n_sections = 6;

// Semantic similarity of a single (changed) formula pair. Counts the bounded
// traces of both formulae and their conjunction over one shared atom universe
// (the union of both formulae's atoms, so the conjunction count never exceeds
// either individual count), then hands the three counts to the shared
// semantic_similarity_from_counts -- the same routine the FRETISH requirement
// pairs use -- so the logarithmic metric and its [0, 1] clamp apply here too.
double formula_pair_semantic_similarity(const Formula& first,
                                        const Formula& second,
                                        std::size_t bound) {
    std::unordered_set<std::string> atoms;
    collect_atoms(first, atoms);
    collect_atoms(second, atoms);
    const std::size_t n_atoms = atoms.size();
    if (n_atoms == 0) {
        return first == second ? 1.0 : 0.0;
    }
    const std::string ltl_first = first.to_string();
    const std::string ltl_second = second.to_string();
    const std::string conjunction =
        "(" + ltl_first + ") & (" + ltl_second + ")";
    // Clamp before counting: past max_representable_step_count the products
    // inside count_traces saturate to infinity, and the assert that catches it
    // is compiled out under NDEBUG, so an unclamped bound yields a silently
    // wrong score in release rather than aborting. TLSF has no timing horizon
    // to raise the bound to (the temporal structure is in the formula itself),
    // so the ceiling is the only adjustment.
    const std::size_t step_count =
        std::min(bound, max_representable_step_count(n_atoms));
    // cached_count_traces, not count_traces: the original spec's formulae are
    // re-counted against every offspring in the population, so one shared
    // memo covers the whole run -- and it is the same cache the FRETISH path
    // uses.
    try {
        const SemanticSimilarityCounts counts{
            cached_count_traces(ltl_first, n_atoms, step_count),
            cached_count_traces(ltl_second, n_atoms, step_count),
            cached_count_traces(conjunction, n_atoms, step_count)};
        return semantic_similarity_from_counts(counts);
    } catch (const Ltl2tgbaAbandoned&) {
        // Unknown, scored as the FRETISH pair scores it; see
        // semantic_similarity in fitness/semantic_similarity.cpp.
        return 0.0;
    }
}

}  // namespace

double tlsf_syntactic_similarity(const tlsf::Specification& spec,
                                 const tlsf::Specification& original,
                                 [[maybe_unused]] const Config& cfg) {
    double total = 0.0;
    std::size_t n_pairs = 0;
    const auto spec_sections = tlsf::sections_of(spec);
    const auto original_sections = tlsf::sections_of(original);
    for (std::size_t section = 0; section < k_n_sections; ++section) {
        const Section& lhs = *spec_sections[section];
        const Section& rhs = *original_sections[section];
        // REQUIRE and ASSERT hold at every step, so their slots compare
        // `G psi`, as the semantic objective and the status components do.
        const bool invariant =
            &lhs == &spec.m_require || &lhs == &spec.m_assert;
        const std::size_t paired = std::min(lhs.size(), rhs.size());
        for (std::size_t i = 0; i < paired; ++i) {
            // A conjunct deleted on one side alone has nothing to compare
            // against, and deletion is the largest change a slot admits, so it
            // scores zero. Deleted on both, the slot matches.
            if (lhs[i].m_removed || rhs[i].m_removed) {
                total += lhs[i].m_removed && rhs[i].m_removed ? 1.0 : 0.0;
                continue;
            }
            if (invariant) {
                total += Formula::make_unary(Formula::Kind::Globally,
                                             lhs[i].m_formula)
                             .syntactic_similarity(Formula::make_unary(
                                 Formula::Kind::Globally, rhs[i].m_formula));
                continue;
            }
            total += lhs[i].m_formula.syntactic_similarity(rhs[i].m_formula);
        }
        // Missing pairs (the size difference) contribute similarity 0.
        n_pairs += std::max(lhs.size(), rhs.size());
    }
    if (n_pairs == 0) {
        return 1.0;
    }
    return total / static_cast<double>(n_pairs);
}

namespace {

SemanticTerms tlsf_semantic_similarity_terms(
    const tlsf::Specification& spec, const tlsf::Specification& original,
    const Config& cfg) {
    const std::size_t bound = cfg.model_counting.default_bound;
    SemanticTerms terms;
    const auto spec_sections = tlsf::sections_of(spec);
    const auto original_sections = tlsf::sections_of(original);
    for (std::size_t section = 0; section < k_n_sections; ++section) {
        const Section& lhs = *spec_sections[section];
        const Section& rhs = *original_sections[section];
        // REQUIRE and ASSERT hold at every step, as the lowering's `G` says,
        // so their slots count the traces of `G psi`: `a & X !a` and `a`
        // share traces, and `G (a & X !a)` has none.
        const bool invariant =
            &lhs == &spec.m_require || &lhs == &spec.m_assert;
        // Eq. 8 of the paper: every slot of either side counts once, and a
        // conjunct present on one side only scores 0.
        terms.m_n_slots += std::max(lhs.size(), rhs.size());
        const std::size_t paired = std::min(lhs.size(), rhs.size());
        for (std::size_t i = 0; i < paired; ++i) {
            // Deleted on both sides, the slot matches, as it does for the
            // syntactic score.
            if (lhs[i] == rhs[i] || (lhs[i].m_removed && rhs[i].m_removed)) {
                terms.m_fixed_sum += 1.0;
                continue;
            }
            // Deleted on one side only: a real change, and the largest the slot
            // admits, so it scores 0. There is no formula left to count, and
            // counting the survivor against nothing would spend a model count
            // on an answer already known.
            if (lhs[i].m_removed || rhs[i].m_removed) {
                continue;
            }
            if (invariant) {
                terms.m_counted.emplace_back(
                    [first = Formula::make_unary(Formula::Kind::Globally,
                                                 lhs[i].m_formula),
                     second = Formula::make_unary(Formula::Kind::Globally,
                                                  rhs[i].m_formula),
                     bound] {
                        return formula_pair_semantic_similarity(first, second,
                                                                bound);
                    });
                continue;
            }
            terms.m_counted.emplace_back([&first = lhs[i].m_formula,
                                          &second = rhs[i].m_formula, bound] {
                return formula_pair_semantic_similarity(first, second, bound);
            });
        }
    }
    return terms;
}

}  // namespace

std::vector<std::string> tlsf_status_components(
    const tlsf::Specification& spec) {
    // A TLSF specification's components are the individual formulae of its six
    // sections; the FRETISH path decomposes differently but scores on the same
    // scale, which is why both route through status_score_mrs.
    std::vector<std::string> components;
    for (const Section* section : tlsf::sections_of(spec)) {
        // REQUIRE and ASSERT hold at every step, as the lowering's `G` says,
        // and `G psi` can be unsatisfiable where psi is not (`a & X !a`).
        const bool invariant =
            section == &spec.m_require || section == &spec.m_assert;
        for (const SectionEntry& entry : *section) {
            // A deleted conjunct is not a component of the specification;
            // scoring its satisfiability would charge a candidate for content
            // it no longer has.
            if (entry.m_removed) {
                continue;
            }
            components.push_back(
                invariant ? Formula::make_unary(Formula::Kind::Globally,
                                                entry.m_formula)
                                .to_string()
                          : entry.m_formula.to_string());
        }
    }
    return components;
}

double tlsf_status(const tlsf::Specification& spec, const Config& cfg,
                   const std::vector<std::size_t>& admission_order,
                   ComponentCheck component_check,
                   std::vector<std::size_t>* refused_slots) {
    if (refused_slots != nullptr) {
        refused_slots->clear();
    }
    SatisfiabilityChecker& sat = global_sat_checker();
    RealizabilityChecker& real = global_real_checker();
    if (cfg.fitness.status_grading == StatusGrading::Aurus) {
        // Sides rather than section formulae, and no component tier.
        // assumption_ltl() and guarantee_ltl() are AuRUS's own environment and
        // system formulae -- INITIALLY & G REQUIRE & ASSUME against PRESET &
        // G ASSERT & GUARANTEE -- so the ladder asks what it asks there.
        return status_score_aurus(
            spec.assumption_ltl(), spec.guarantee_ltl(), sat, [&spec, &real] {
                // Realizability alone, with no well-separation query behind
                // it, unlike the walk below. See status_score_aurus.
                return real
                    .check_realizability_ltl(spec.to_game_ltl(), spec.m_inputs,
                                             spec.m_outputs,
                                             tlsf::specification_sides(spec))
                    .value_or(false);
            });
    }
    // An empty component list passes the tier vacuously, which is exactly what
    // ComponentCheck::Skipped asks for; the walk below already handles it.
    const std::vector<std::string> components =
        component_check == ComponentCheck::Included
            ? tlsf_status_components(spec)
            : std::vector<std::string>{};
    std::vector<std::size_t> owners;
    const std::vector<tlsf::CoreFormula> parts = tlsf::split_guarantee_parts(
        spec, refused_slots != nullptr ? &owners : nullptr);
    std::vector<std::size_t> refused_parts;
    const double score = status_score_mrs(
        components, parts.size(), sat,
        [&spec, &parts, &real](const std::vector<std::size_t>& indices) {
            const tlsf::Specification subset =
                tlsf::build_part_subset(spec, parts, indices);
            // Undecided resolves as unrealizable, so the part is rejected:
            // a timed-out query must not buy a candidate a point.
            return real.check_realizability_ltl(
                           subset.to_game_ltl(), subset.m_inputs,
                           subset.m_outputs, tlsf::specification_sides(subset))
                       .value_or(false) &&
                   !specification_is_not_well_separated(subset, real);
        },
        admission_order,
        "(" + spec.assumption_ltl() + ") & (" + spec.guarantee_ltl() + ")",
        cfg.runtime.mrs_speculation_depth,
        refused_slots != nullptr ? &refused_parts : nullptr);
    if (refused_slots != nullptr) {
        // Several parts can come from one conjunct. The parts ascend, and so
        // do their owners, so a refused conjunct repeats only adjacently.
        for (const std::size_t part : refused_parts) {
            const std::size_t slot = owners[part];
            if (refused_slots->empty() || refused_slots->back() != slot) {
                refused_slots->push_back(slot);
            }
        }
    }
    return score;
}

namespace {

struct TlsfScorers {
    static double syntactic(const tlsf::Specification& spec,
                            const tlsf::Specification& original,
                            const Config& cfg) {
        return tlsf_syntactic_similarity(spec, original, cfg);
    }

    static SemanticTerms semantic_terms(const tlsf::Specification& spec,
                                        const tlsf::Specification& original,
                                        const Config& cfg) {
        return tlsf_semantic_similarity_terms(spec, original, cfg);
    }

    // The walk's parts are split out of section conjuncts, and each refused
    // part reports the conjunct it came from.
    static double status(const tlsf::Specification& spec, const Config& cfg,
                         const std::vector<std::size_t>& order,
                         ComponentCheck component_check,
                         std::vector<std::size_t>* refused) {
        return tlsf_status(spec, cfg, order, component_check, refused);
    }

    static std::vector<std::string> status_components(
        const tlsf::Specification& spec) {
        return tlsf_status_components(spec);
    }

    // One synthesis query per live guarantee conjunct, the greedy walk's worst
    // case.
    static double status_walk_cost(const tlsf::Specification& spec) {
        return k_part_cost_synthesis *
               static_cast<double>(tlsf::count_live_guarantees(spec));
    }

    // Built on the specification being evolved.
    static std::vector<std::size_t> admission_order(
        const tlsf::Specification& original) {
        const std::vector<tlsf::CoreFormula> parts =
            tlsf::split_guarantee_parts(original);
        RealizabilityChecker& real = global_real_checker();
        return conflict_degree_order(
            parts.size(), [&original, &parts,
                           &real](const std::vector<std::size_t>& indices) {
                const tlsf::Specification subset =
                    tlsf::build_part_subset(original, parts, indices);
                // The same oracle tlsf_status walks with, undecided resolving
                // as unrealizable in the same direction.
                return real.check_realizability_ltl(
                               subset.to_game_ltl(), subset.m_inputs,
                               subset.m_outputs,
                               tlsf::specification_sides(subset))
                           .value_or(false) &&
                       !specification_is_not_well_separated(subset, real);
            });
    }
};

}  // namespace

AggregateWeightedFitnessFunctionT<tlsf::Specification>
tlsf_get_fitness_function(const tlsf::Specification& original,
                          const Config& cfg) {
    return make_fitness_function<tlsf::Specification, TlsfScorers>(original,
                                                                   cfg);
}
