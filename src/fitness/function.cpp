#include "fitness/function.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "filter/well_separation.hpp"
#include "fitness/factory.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/status.hpp"
#include "fitness/syntactic_similarity.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"

namespace {

struct FretishScorers {
    static double syntactic(const Specification& spec,
                            const Specification& original,
                            const Config& /*cfg*/) {
        return syntactic_similarity(spec, original);
    }

    static SemanticTerms semantic_terms(const Specification& spec,
                                        const Specification& original,
                                        const Config& cfg) {
        return semantic_similarity_terms(spec, original,
                                         cfg.default_model_counting_bound);
    }

    static double status(const Specification& spec, const Config& cfg,
                         const std::vector<std::size_t>& slot_order,
                         ComponentCheck component_check,
                         std::vector<std::size_t>* refused) {
        return specification_status(spec, global_sat_checker(),
                                    global_real_checker(), cfg.status_grading,
                                    slot_order, component_check,
                                    cfg.mrs_speculation_depth, refused);
    }

    static std::vector<std::string> status_components(
        const Specification& spec) {
        return specification_status_components(spec);
    }

    // One synthesis query per live guarantee, the greedy walk's worst case.
    // Only the order this induces over a region's parts is read, so an upper
    // bound is the right shape of estimate.
    static double status_walk_cost(const Specification& spec) {
        return k_part_cost_synthesis *
               static_cast<double>(live_indices(spec.m_guarantees).size());
    }

    static std::vector<std::size_t> admission_order(
        const Specification& original_spec) {
        const std::vector<std::size_t> slots =
            live_indices(original_spec.m_guarantees);
        RealizabilityChecker& real = global_real_checker();
        const std::vector<std::size_t> positions = conflict_degree_order(
            slots.size(), [&original_spec, &slots,
                           &real](const std::vector<std::size_t>& indices) {
                // As with_guarantee_subset in status.cpp builds it.
                static_assert(sizeof(Specification) ==
                              5 * sizeof(std::vector<int>));
                Specification subset;
                subset.m_assumptions = original_spec.m_assumptions;
                subset.m_in_atoms = original_spec.m_in_atoms;
                subset.m_out_atoms = original_spec.m_out_atoms;
                subset.m_modes = original_spec.m_modes;
                subset.m_guarantees.reserve(indices.size());
                for (const std::size_t index : indices) {
                    subset.m_guarantees.push_back(
                        original_spec.m_guarantees[slots[index]]);
                }
                // The same oracle specification_status walks with, undecided
                // resolving as unrealizable in the same direction.
                return real.check_realizability(subset).value_or(false) &&
                       !specification_is_not_well_separated(subset, real);
            });
        // Returned as slots, which survive a guarantee being removed; positions
        // do not. See specification_status.
        std::vector<std::size_t> slot_order;
        slot_order.reserve(positions.size());
        for (const std::size_t position : positions) {
            slot_order.push_back(slots[position]);
        }
        return slot_order;
    }
};

}  // namespace

AggregateWeightedFitnessFunction get_fitness_function(
    const Specification& original_spec, const Config& cfg) {
    return make_fitness_function<Specification, FretishScorers>(original_spec,
                                                                cfg);
}
