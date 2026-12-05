#include "filter/implication.hpp"

#include <cstdint>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

#include "config.hpp"
#include "filter/antichain.hpp"
#include "filter/implication_check.hpp"
#include "fitness/syntactic_similarity.hpp"
#include "psp/filter.hpp"
#include "psp/fitness.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/fitness.hpp"
#include "tlsf/specification.hpp"

std::optional<bool> implication_verdict(const Specification& from,
                                        const Specification& dest,
                                        SatisfiabilityChecker& checker,
                                        ImplicationOrder order) {
    return spec_implies(from, dest, checker, order);
}

std::optional<bool> implication_verdict(const tlsf::Specification& from,
                                        const tlsf::Specification& dest,
                                        SatisfiabilityChecker& checker,
                                        ImplicationOrder order) {
    return tlsf_spec_implies(from, dest, checker, order);
}

std::optional<bool> implication_verdict(const psp::Specification& from,
                                        const psp::Specification& dest,
                                        SatisfiabilityChecker& checker,
                                        ImplicationOrder order) {
    return psp::spec_implies(from, dest, checker, order);
}

namespace {

double similarity_to(const Specification& spec, const Specification& original,
                     const Config& /*cfg*/) {
    return syntactic_similarity(spec, original);
}

double similarity_to(const tlsf::Specification& spec,
                     const tlsf::Specification& original, const Config& cfg) {
    return tlsf_syntactic_similarity(spec, original, cfg);
}

double similarity_to(const psp::Specification& spec,
                     const psp::Specification& original,
                     const Config& /*cfg*/) {
    return psp::syntactic_similarity(spec, original);
}

}  // namespace

template <typename Spec>
FilterFunctionT<Spec> make_dedup_filter() {
    return {"dedup",
            [](std::vector<Spec> pop) {
                std::unordered_set<Spec> seen;
                seen.reserve(pop.size());
                std::vector<Spec> survivors;
                survivors.reserve(pop.size());
                for (Spec& spec : pop) {
                    // The set has to own a copy to key on; the survivor is
                    // then moved, so a kept candidate costs one copy rather
                    // than two.
                    if (seen.insert(spec).second) {
                        survivors.push_back(std::move(spec));
                    }
                }
                return survivors;
            },
            FilterKind::Preference};
}

template <typename Spec>
FilterFunctionT<Spec> make_implication_filter(
    SatisfiabilityChecker& checker, ImplicationOrder order,
    SimilarityKeyT<Spec> similarity,
    const GenerationProgressCallback& on_progress) {
    return {"implication",
            [&checker, order, similarity = std::move(similarity),
             on_progress](std::vector<Spec> pop) {
                antichain::reset_stats();
                if (pop.size() <= 1) {
                    return pop;
                }
                const std::vector<uint8_t> subsumed = antichain::subsumed_in(
                    pop,
                    [&checker, order](const Spec& lhs, const Spec& rhs) {
                        return implication_verdict(lhs, rhs, checker, order)
                            .value_or(false);
                    },
                    similarity, on_progress, order);
                std::vector<Spec> maximal;
                for (std::size_t i = 0; i < pop.size(); ++i) {
                    if (subsumed[i] == 0U) {
                        maximal.push_back(std::move(pop[i]));
                    }
                }
                return maximal;
            },
            FilterKind::Preference};
}

template <typename Spec>
SimilarityKeyT<Spec> syntactic_similarity_key(Spec original,
                                              const Config& cfg) {
    // Both captured by value: the returned key outlives this call, and the
    // filters it goes into are held for the whole run.
    return [original = std::move(original), cfg](const Spec& spec) mutable {
        return similarity_to(spec, original, cfg);
    };
}

template FilterFunctionT<Specification> make_dedup_filter<Specification>();
template FilterFunctionT<tlsf::Specification>
make_dedup_filter<tlsf::Specification>();
template FilterFunctionT<psp::Specification>
make_dedup_filter<psp::Specification>();
template FilterFunctionT<Specification> make_implication_filter<Specification>(
    SatisfiabilityChecker&, ImplicationOrder, SimilarityKeyT<Specification>,
    const GenerationProgressCallback&);
template FilterFunctionT<tlsf::Specification>
make_implication_filter<tlsf::Specification>(
    SatisfiabilityChecker&, ImplicationOrder,
    SimilarityKeyT<tlsf::Specification>, const GenerationProgressCallback&);
template FilterFunctionT<psp::Specification>
make_implication_filter<psp::Specification>(SatisfiabilityChecker&,
                                            ImplicationOrder,
                                            SimilarityKeyT<psp::Specification>,
                                            const GenerationProgressCallback&);
template SimilarityKeyT<Specification> syntactic_similarity_key<Specification>(
    Specification, const Config&);
template SimilarityKeyT<tlsf::Specification>
syntactic_similarity_key<tlsf::Specification>(tlsf::Specification,
                                              const Config&);
template SimilarityKeyT<psp::Specification>
syntactic_similarity_key<psp::Specification>(psp::Specification, const Config&);
