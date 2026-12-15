#include "repair_modes.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "filter/streaming_maximal.hpp"
#include "fitness/function.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/climb.hpp"
#include "genetic/demotion.hpp"
#include "genetic/generation.hpp"
#include "genetic/generation_loop.hpp"
#include "genetic/order_crossover.hpp"
#include "genetic/output_gate.hpp"
#include "genetic/random_source.hpp"
#include "genetic/scored.hpp"
#include "runner/black.hpp"
#include "tlsf/ordered_language.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace tlsf::internal {

SearchOutput<Specification> run_monolithic(
    const Specification& original, const Config& cfg,
    const RandomSource& random_source,
    const AggregateWeightedFitnessFunctionT<Specification>& fitness,
    const std::string& output_dir, SearchBudget& budget,
    StreamingMaximalFilter<Specification>* stream) {
    RepairAccumulator<Specification> accumulator =
        make_repair_accumulator<Specification>(
            output_dir, ".tlsf",
            [](const Specification& spec) { return write(spec); }, budget,
            stream);
    // Each repair's slots, read against original.slots.tsv offline.
    accumulator.with_sidecar(".slots.tsv", [](const Specification& spec) {
        return write_slots(spec);
    });
    const std::vector<FilterFunctionT<Specification>> filters =
        get_filter_functions(original, global_sat_checker(),
                             cfg.runtime.max_scoring_failure_rate,
                             cfg.filters.assumption_vacuity);
    const std::vector<Specification> seed_population(
        cfg.genetic.population_size, original);
    SearchResult<Specification> searched = run_generations(
        cfg, score_population(cfg.runtime, seed_population, fitness), fitness,
        filters, random_source, accumulator, budget, &original);
    // On every run, as on FRETISH and PSP. The rule launches no process and
    // draws nothing, and its syntactic memo holds verdicts that are a function
    // of their key alone, so warming it moves no later decision.
    if (const std::optional<std::size_t> status_index =
            status_objective_index(cfg.fitness)) {
        DemotionStats::final_front =
            final_front_gutting(searched.population, *status_index);
    }
    RepairTransform<Specification> climb;
    if (cfg.filters.climb_output) {
        // As on FRETISH and PSP: each climb result is accumulated like any
        // other gate-passing candidate.
        climb = [&cfg, &original, &accumulator, &budget,
                 accepts = climb_gate<Specification>(
                     cfg, status_objective_of(fitness))](
                    const std::vector<Specification>& repairs) {
            std::vector<Specification> climbed = climb_repairs(
                repairs, original, accepts, cfg.filters.climb_orders,
                cfg.filters.climb_formula_sites);
            const std::size_t generation = budget.generations() + 1;
            for (const Specification& spec : climbed) {
                accumulator.insert(spec, generation);
            }
            return climbed;
        };
    }
    return finish_search(cfg, std::move(searched), accumulator.specifications(),
                         fitness, stream, make_maximal_screen(original, cfg),
                         climb);
}

}  // namespace tlsf::internal
