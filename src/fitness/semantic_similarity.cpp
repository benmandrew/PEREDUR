#include "fitness/semantic_similarity.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <variant>
#include <vector>

#include "fitness/model_counter.hpp"
#include "fitness/slot_mean.hpp"
#include "fitness/syntactic_similarity.hpp"
#include "fitness/transfer_matrix.hpp"
#include "formula_key.hpp"
#include "runner/spot.hpp"

namespace {

// One directional containment term: how much of @p whole's satisfying traces
// are shared, as the ratio of the counts' logarithms. Since trace counts grow
// like lambda^k, that tends to the ratio of the two languages' growth rates and
// stays roughly constant as the bound grows, where the plain count ratio decays
// toward 0. A count of 1 has no exponential regime to compare (log 1 == 0), so
// the term falls back to membership at that boundary. The clamp holds it to
// [0, 1] when rounding pushes shared a few ulps past whole.
double directional_containment(Count shared, Count whole) {
    if (whole <= 1) {
        return shared >= whole ? 1.0 : 0.0;
    }
    if (shared <= 1) {
        return 0.0;
    }
    return std::clamp(std::log(static_cast<double>(shared)) /
                          std::log(static_cast<double>(whole)),
                      0.0, 1.0);
}

// The number of timepoints a timing constrains, i.e. the first step count at
// which its deadline has been reached. Eventually and Always have no deadline,
// so they impose no requirement on the bound and return 0.
std::size_t timing_horizon(const Timing& timing) {
    return std::visit(
        [](const auto& value) -> std::size_t {
            using T = std::decay_t<decltype(value)>;
            // Both close their window at m_ticks, so both are due at the tick
            // after it.
            constexpr bool is_window = std::is_same_v<T, timing::WithinTicks> ||
                                       std::is_same_v<T, timing::ForTicks>;
            if constexpr (std::is_same_v<T, timing::Immediately>) {
                return 1;
            } else if constexpr (std::is_same_v<T, timing::NextTimepoint>) {
                return 2;
            } else if constexpr (is_window) {
                return value.m_ticks + 1;
            } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
                // The response falls due at m_ticks + 1, one past the window
                // in which it must not hold.
                return value.m_ticks + 2;
            } else {
                // A stop condition bounds no tick count either.
                static_assert(std::is_same_v<T, timing::Eventually> ||
                              std::is_same_v<T, timing::Always> ||
                              timing::k_carries_stop<T>);
                return 0;
            }
        },
        timing);
}

// A bounded timing compiles to a safety automaton (ltl2tgba emits
// "acc-name: all") that rejects by running out of transitions at its deadline;
// Eventually compiles to a complete Buchi automaton where rejection rides
// entirely on the accepting mask. Counting k-step traces asks both the same
// question only once k reaches the bounded operand's deadline -- below it the
// safety automaton still counts traces that already missed the deadline, which
// breaks conjunction_count <= min(individual counts) and lets the similarity
// ratio exceed 1. Raising k to the horizon costs almost nothing (the bound
// barely moves wall time, which is dominated by black/ltlsynt), so prefer it.
//
// The ceiling wins ties: a k past max_representable_step_count would overflow
// Count. Clamping there can land back under the horizon for atom-rich
// requirements, which reopens the ratio defect -- a wrong-but-bounded score is
// preferred to a silently saturated count.
std::size_t effective_step_count(const Requirement& requirement,
                                 const Requirement& other_requirement,
                                 std::size_t step_count, std::size_t n_atoms) {
    const std::size_t horizon =
        std::max(timing_horizon(requirement.m_timing),
                 timing_horizon(other_requirement.m_timing));
    return std::min(std::max(step_count, horizon),
                    max_representable_step_count(n_atoms));
}

SemanticSimilarityCounts count_semantic_similarity_terms(
    const Requirement& requirement, const Requirement& other_requirement,
    std::size_t step_count) {
    // All three systems must use the same atom universe so that the
    // conjunction count is always <= each individual count, keeping
    // the similarity ratio in [0, 1]. A shared universe is necessary but not
    // sufficient: see effective_step_count for the bound's role.
    const std::size_t n_atoms =
        count_joint_atoms(requirement, other_requirement);
    const std::size_t steps = effective_step_count(
        requirement, other_requirement, step_count, n_atoms);
    const std::string ltl = requirement_to_ltl(requirement);
    const std::string other_ltl = requirement_to_ltl(other_requirement);
    const std::string conjunction_ltl = "(" + ltl + ") & (" + other_ltl + ")";
    return {
        cached_count_traces(ltl, n_atoms, steps),
        cached_count_traces(other_ltl, n_atoms, steps),
        cached_count_traces(conjunction_ltl, n_atoms, steps),
    };
}

}  // namespace

Count cached_count_traces(const std::string& ltl, std::size_t n_total_atoms,
                          std::size_t step_count) {
    static std::unordered_map<std::string, Count> cache;
    static std::mutex cache_mutex;
    // The renamed canonical form: a trace count over a fixed atom universe is
    // invariant under a bijection on the atoms, and the universe is pinned by
    // n_total_atoms, which stays in the key for that reason.
    const std::string key = formula_key::renamed(ltl) + "|" +
                            std::to_string(n_total_atoms) + "|" +
                            std::to_string(step_count);
    {
        std::scoped_lock lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            CountTracesStats::n_hits++;
            return found->second;
        }
        CountTracesStats::n_misses++;
    }
    const TransferSystem system =
        build_transfer_system_from_ltl(ltl, n_total_atoms);
    const Count count = count_traces(system, step_count);
    std::scoped_lock lock(cache_mutex);
    cache.emplace(key, count);
    return count;
}

std::size_t max_representable_step_count(std::size_t n_atoms) {
    // sizeof(Count) would overstate the limit, since only the 15-bit exponent
    // governs range.
    constexpr auto max_exponent =
        static_cast<std::size_t>(std::numeric_limits<Count>::max_exponent);
    return n_atoms == 0 ? max_exponent - 1 : (max_exponent - 1) / n_atoms;
}

double semantic_similarity_from_counts(const SemanticSimilarityCounts& counts) {
    if (counts.m_requirement_count == 0 &&
        counts.m_other_requirement_count == 0) {
        return 1.0;
    }
    if (counts.m_requirement_count == 0 ||
        counts.m_other_requirement_count == 0) {
        return 0.0;
    }
    const double first = directional_containment(counts.m_conjunction_count,
                                                 counts.m_requirement_count);
    const double second = directional_containment(
        counts.m_conjunction_count, counts.m_other_requirement_count);
    // Harmonic mean of the two directional containment terms: unlike the
    // arithmetic mean, this can't be pulled up to 0.5 by one term alone
    // hitting 1 (e.g. a requirement weakened to a tautology, which trivially
    // contains the original and makes second == 1 regardless of how small
    // first is). Mutually exclusive requirements give first == second == 0,
    // which the formula below would otherwise divide as 0/0.
    if (first == 0.0 && second == 0.0) {
        return 0.0;
    }
    return (2.0 * first * second) / (first + second);
}

double semantic_similarity(const Requirement& requirement,
                           const Requirement& other_requirement,
                           std::size_t step_count) {
    try {
        const SemanticSimilarityCounts counts = count_semantic_similarity_terms(
            requirement, other_requirement, step_count);
        return semantic_similarity_from_counts(counts);
    } catch (const Ltl2tgbaAbandoned&) {
        // Unknown, paid what the worst score pays, as an undecided status
        // query is: a timeout must not promote a candidate. Raising instead
        // drops the individual, and a timeout on a formula every candidate
        // shares (the original's own requirement) drops a whole generation
        // and aborts the run at max_scoring_failure_rate.
        return 0.0;
    }
}

double semantic_pair_similarity(const Requirement& requirement,
                                const Requirement& other_requirement,
                                std::size_t step_count) {
    // Equal weights: the 2026-10-06 keyword weight sweep found 0.25, 0.5 and
    // 0.75 select the same first front, so the midpoint stands.
    return (semantic_similarity(requirement, other_requirement, step_count) +
            keyword_order_similarity(requirement, other_requirement)) /
           2.0;
}

std::vector<ChangedRequirementPair> changed_requirement_pairs(
    const Specification& specification,
    const Specification& other_specification) {
    assert(!specification.m_assumptions.empty() ||
           !specification.m_guarantees.empty());
    assert(!other_specification.m_assumptions.empty() ||
           !other_specification.m_guarantees.empty());
    std::vector<ChangedRequirementPair> pairs;
    // The two specifications need not have the same number of requirements:
    // the p_add_assumption mutation grows a candidate's assumption list
    // relative to the original it is scored against. Only the slots both sides
    // hold can pair; semantic_similarity_terms scores the surplus.
    const auto collect = [&pairs](bool is_guarantee,
                                  const std::vector<Requirement>& reqs1,
                                  const std::vector<Requirement>& reqs2) {
        const std::size_t common = std::min(reqs1.size(), reqs2.size());
        for (std::size_t i = 0; i < common; ++i) {
            // Tombstoned on both sides, the slot matches whatever formula
            // each tombstone still carries.
            if (reqs1[i] == reqs2[i] ||
                (reqs1[i].m_removed && reqs2[i].m_removed)) {
                continue;
            }
            pairs.push_back({is_guarantee, i, &reqs1[i], &reqs2[i],
                             reqs1[i].m_removed || reqs2[i].m_removed});
        }
    };
    collect(false, specification.m_assumptions,
            other_specification.m_assumptions);
    collect(true, specification.m_guarantees, other_specification.m_guarantees);
    return pairs;
}

SemanticTerms semantic_similarity_terms(
    const Specification& specification,
    const Specification& other_specification, std::size_t step_count) {
    const std::vector<ChangedRequirementPair> changed =
        changed_requirement_pairs(specification, other_specification);
    // Eq. 8 of the paper: every slot of either side counts once. A slot the
    // changed pairs do not name is either unchanged, scoring 1, or a surplus
    // requirement on one side, scoring 0.
    const std::size_t n_slots =
        std::max(specification.m_assumptions.size(),
                 other_specification.m_assumptions.size()) +
        std::max(specification.m_guarantees.size(),
                 other_specification.m_guarantees.size());
    const std::size_t n_common =
        std::min(specification.m_assumptions.size(),
                 other_specification.m_assumptions.size()) +
        std::min(specification.m_guarantees.size(),
                 other_specification.m_guarantees.size());
    SemanticTerms terms;
    terms.m_n_slots = n_slots;
    terms.m_fixed_sum = static_cast<double>(n_common - changed.size());
    for (const ChangedRequirementPair& pair : changed) {
        // Removed on one side only: the largest change the slot admits, so it
        // scores 0. There is no formula left to count, and counting the
        // survivor against nothing would charge a model count for an answer
        // already known.
        if (pair.m_removed) {
            continue;
        }
        terms.m_counted.emplace_back([&first = *pair.m_requirement,
                                      &second = *pair.m_other_requirement,
                                      step_count] {
            return semantic_pair_similarity(first, second, step_count);
        });
    }
    return terms;
}

double semantic_similarity(const Specification& specification,
                           const Specification& other_specification,
                           std::size_t step_count) {
    const SemanticTerms terms = semantic_similarity_terms(
        specification, other_specification, step_count);
    std::vector<double> values;
    values.reserve(terms.m_counted.size());
    for (const std::function<double()>& term : terms.m_counted) {
        values.push_back(term());
    }
    return slot_mean(terms.m_fixed_sum, terms.m_n_slots, values);
}

double semantic_similarity(const Specification& specification,
                           const Specification& other_specification,
                           const Config& cfg) {
    return semantic_similarity(specification, other_specification,
                               cfg.default_model_counting_bound);
}
