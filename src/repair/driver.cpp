#include "driver.hpp"

#include <chrono>
#include <cstddef>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "crash/crash_handler.hpp"
#include "evolution.hpp"
#include "filter/streaming_maximal.hpp"
#include "fitness/function.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/climb.hpp"
#include "genetic/deadline.hpp"
#include "genetic/demotion.hpp"
#include "genetic/filter_report.hpp"
#include "genetic/generation.hpp"
#include "genetic/generation_loop.hpp"
#include "genetic/order_crossover.hpp"
#include "genetic/output_gate.hpp"
#include "genetic/random_source.hpp"
#include "manifest.hpp"
#include "profile.hpp"
#include "psp/fitness.hpp"
#include "psp/ordered_language.hpp"
#include "psp/pipeline.hpp"
#include "psp/specification.hpp"
#include "repair_file.hpp"
#include "repair_steps.hpp"
#include "reports.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "serialisation.hpp"
#include "structured_slots.hpp"
#include "termination.hpp"
#include "tlsf/pipeline.hpp"

namespace {

std::string format_crash_metadata(std::size_t seed,
                                  const std::string& input_path,
                                  const Config& cfg) {
    std::ostringstream out;
    out << "Input:            " << input_path << "\n";
    out << "Config:\n";
    out << "  Seed:           " << seed << "\n";
    out << "  Generations:    " << cfg.genetic.generations << "\n";
    out << "  Population:     " << cfg.genetic.population_size << "\n";
    out << "  Crossover rate: " << cfg.genetic.crossover_rate << "\n";
    out << "  Mutation rate:  " << cfg.genetic.mutation_rate << "\n";
    out << "  p_trigger:      " << cfg.mutation.p_trigger << "\n";
    out << "  p_response:     " << cfg.mutation.p_response << "\n";
    out << "  p_timing:       " << cfg.mutation.p_timing << "\n";
    out << "  Weight syn:     " << cfg.fitness.weight_syntactic << "\n";
    out << "  Weight sem:     " << cfg.fitness.weight_semantic << "\n";
    out << "  Weight status:  " << cfg.fitness.weight_status;
    return out.str();
}

// Warned rather than rejected: campaign configs and example-config.toml set
// every key, so a shared config always carries the other path's keys, and only
// a changed value says the config asked for something this run will not do.
void warn_ignored_keys(const Config& cfg, RepairInput input) {
    const char* run = "FRETISH";
    if (input == RepairInput::Tlsf) {
        run = "TLSF";
    } else if (input == RepairInput::Psp) {
        run = "PSP";
    }
    for (const std::string& key : ignored_non_default_keys(cfg, input)) {
        std::cerr << "warning: config key " << key << " is read only on the "
                  << key_reader_name(key) << " path; this " << run
                  << " run ignores it\n";
    }
}

// Warns about the other path's config keys, fixes the seed, and registers the
// crash metadata: what both runs do before reading their input. Returns the
// seed the run uses, drawn from the random device when @p seed is absent.
std::size_t begin_run(const Config& cfg, const std::string& input_path,
                      const std::string& output_dir,
                      const std::optional<std::size_t>& seed,
                      RepairInput input) {
    warn_ignored_keys(cfg, input);
    std::size_t effective_seed = 0;
    if (seed.has_value()) {
        effective_seed = *seed;
    } else {
        std::random_device rng_dev;
        effective_seed = static_cast<std::size_t>(rng_dev());
    }
    register_crash_metadata(
        format_crash_metadata(effective_seed, input_path, cfg));
    termination::watch(cfg, input_path, output_dir, effective_seed, input);
    return effective_seed;
}

// The reports both runs end with, and then the manifest and the closing
// `Done in` line. Every figure is read from @p budget's clock, which has the
// same origin as the manifest's wall_s.
void end_run(const Config& cfg, const std::vector<FilterRunStats>& filter_stats,
             const std::string& input_path, const std::string& output_dir,
             std::size_t seed, const SearchBudget& budget, RepairInput input) {
    // From here SIGTERM no longer stops the run: it writes its own manifest.
    termination::finish();
    print_scoring_report();
    if (cfg.report.diagnostics) {
        print_filter_report(filter_stats);
        print_diagnostics_report();
    }
    if (cfg.report.cpu_timing) {
        print_cpu_report(budget.elapsed_s());
    }
    // The per-tool rows say how long each tool took; the scope profile says
    // where inside a call that went. No-op unless PEREDUR_PROFILE is set, so
    // it is not tied to --diagnostics.
    profile::report_if_enabled();
    // After the reports, so the per-tool counts it records are the run's
    // totals.
    write_run_manifest(output_dir, input_path, seed, cfg, budget, input);
    // Last, so the figure covers the same work on both paths.
    std::cout << "Done in " << std::fixed << std::setprecision(2)
              << budget.elapsed_s() << "s\n";
}

}  // namespace

int run_tlsf_repair(const Config& cfg, const std::string& input_path,
                    const std::string& output_dir,
                    const std::optional<std::size_t>& seed) {
    // Measured from process start, the same origin as the run's reported
    // wall_s: a deadline the manifest's own clock disagrees with would put a
    // run over its cap and record it under.
    SearchBudget budget(cfg.genetic, std::chrono::steady_clock::now());
    // Under deadline_mode = "finish", from the same origin.
    const RunDeadline deadline(cfg.genetic, std::chrono::steady_clock::now());
    const std::size_t effective_seed =
        begin_run(cfg, input_path, output_dir, seed, RepairInput::Tlsf);
    const termination::SearchScope search_scope(budget);
    const RandomSource random_source =
        make_random_source_from_seed(effective_seed);
    try {
        const std::optional<std::vector<FilterRunStats>> filter_stats =
            tlsf::run_repair(input_path, output_dir, cfg, random_source,
                             budget);
        if (!filter_stats.has_value()) {
            return 1;
        }
        end_run(cfg, *filter_stats, input_path, output_dir, effective_seed,
                budget, RepairInput::Tlsf);
    } catch (const std::exception& exc) {
        std::cerr << "fatal: " << exc.what() << "\n";
        return 1;
    }
    return 0;
}

int run_fretish_repair(const Config& cfg, const std::string& input_path,
                       const std::string& output_dir,
                       const std::optional<std::size_t>& seed) {
    // Under deadline_mode = "finish", measured from here rather than from the
    // search budget's origin below: the run is what must end by max_wall_s,
    // loading and scoring the seed population included.
    const RunDeadline deadline(cfg.genetic, std::chrono::steady_clock::now());
    const std::size_t effective_seed =
        begin_run(cfg, input_path, output_dir, seed, RepairInput::Fretish);
    const RandomSource random_source =
        make_random_source_from_seed(effective_seed);
    Specification original_spec;
    try {
        original_spec = load_specification(input_path);
    } catch (const std::exception& exc) {
        std::cerr << exc.what() << "\n";
        return 1;
    }
    if (!screen_original(
            original_spec, input_path, environment_signals(original_spec),
            original_spec.m_out_atoms,
            [&original_spec] {
                return global_real_checker().check_realizability(original_spec);
            },
            cfg)) {
        return 1;
    }
    const AggregateWeightedFitnessFunction fitness_function =
        get_fitness_function(original_spec, cfg);
    const std::vector<FilterFunction> filter_functions = get_filter_functions(
        original_spec, global_sat_checker(),
        cfg.runtime.max_scoring_failure_rate, cfg.filters.assumption_vacuity);
    std::vector<ScoredSpecification> population =
        cfg.genetic.spread_init
            ? spread_population(original_spec, fitness_function, cfg,
                                random_source)
            : original_population(original_spec, fitness_function,
                                  cfg.genetic.population_size);

    announce_seed(effective_seed);

    // Started here rather than at process start, matching AuRUS: its
    // startRunningTime is set on entry to evolve(count), after the initial
    // population has been built and scored, so neither tool's deadline is
    // charged for loading its input.
    SearchBudget budget(cfg.genetic, std::chrono::steady_clock::now());
    const termination::SearchScope search_scope(budget);
    try {
        // Null unless the implication filter is on, and then the final screens
        // run while the search does; destroyed unfinished if anything below
        // throws.
        const std::unique_ptr<StreamingMaximalFilter<Specification>> stream =
            make_maximal_stream(original_spec, cfg, output_dir);
        RepairAccumulator<Specification> accumulator =
            make_repair_accumulator<Specification>(
                output_dir, ".json",
                [](const Specification& spec) {
                    const nlohmann::json jobj = spec;
                    return jobj.dump(2) + "\n";
                },
                budget, stream.get());
        // Each repair's slots, read against original.slots.tsv offline.
        open_repair_file(output_dir + "/original.slots.tsv")
            << write_structured_slots(original_spec);
        accumulator.with_sidecar(".slots.tsv", [](const Specification& spec) {
            return write_structured_slots(spec);
        });
        SearchResult<Specification> evolved = run_generations(
            cfg, std::move(population), fitness_function, filter_functions,
            random_source, accumulator, budget, &original_spec);
        if (const std::optional<std::size_t> status_index =
                status_objective_index(cfg.fitness)) {
            DemotionStats::final_front =
                final_front_gutting(evolved.population, *status_index);
        }
        RepairTransform<Specification> climb;
        if (cfg.filters.climb_output) {
            // Every climb result passed the output gate, so it is accumulated
            // like any other gate-passing candidate: it gets a file, an index
            // row stamped with the time the climb ended, and a name in the
            // stream, without which maximal.tsv could not list it. The climb's
            // results reach the final filters through its return value; the
            // stream's copy only completes maximal.tsv. The
            // generation in its file name is one past the last the search
            // ran. A result the search had already accumulated keeps its
            // first file.
            climb = [&cfg, &original_spec, &accumulator, &budget,
                     accepts = climb_gate(
                         cfg, status_objective_of(fitness_function))](
                        const std::vector<Specification>& repairs) {
                std::vector<Specification> climbed = climb_repairs(
                    repairs, original_spec, accepts, cfg.filters.climb_orders,
                    cfg.filters.climb_formula_sites);
                const std::size_t generation = budget.generations() + 1;
                for (const Specification& spec : climbed) {
                    accumulator.insert(spec, generation);
                }
                return climbed;
            };
        }
        const SearchOutput<Specification> output =
            finish_search(cfg, std::move(evolved), accumulator.specifications(),
                          fitness_function, stream.get(),
                          make_maximal_screen(original_spec, cfg), climb);
        write_specifications(output.repairs, fitness_function, output_dir);
        print_repair_summary(output.n_realizable, output.repairs.size(),
                             cfg.filters.run_implication, output_dir);
        if (cfg.report.repair_summary) {
            print_repair_changes(original_spec, output.repairs);
        }
        end_run(cfg, output.filter_stats, input_path, output_dir,
                effective_seed, budget, RepairInput::Fretish);
    } catch (const std::exception& exc) {
        std::cerr << "fatal: " << exc.what() << "\n";
        return 1;
    }
    return 0;
}

int run_psp_repair(const Config& cfg, const std::string& input_path,
                   const std::string& output_dir,
                   const std::optional<std::size_t>& seed) {
    // As on FRETISH.
    const RunDeadline deadline(cfg.genetic, std::chrono::steady_clock::now());
    const std::size_t effective_seed =
        begin_run(cfg, input_path, output_dir, seed, RepairInput::Psp);
    const RandomSource random_source =
        make_random_source_from_seed(effective_seed);
    psp::Specification original_spec;
    try {
        original_spec = psp::load_specification(input_path);
    } catch (const std::exception& exc) {
        std::cerr << exc.what() << "\n";
        return 1;
    }
    if (!screen_original(
            original_spec, input_path, original_spec.m_in_atoms,
            original_spec.m_out_atoms,
            [&original_spec] {
                return psp::check_realizability(original_spec);
            },
            cfg)) {
        return 1;
    }
    const AggregateWeightedFitnessFunctionT<psp::Specification>
        fitness_function = psp::get_fitness_function(original_spec, cfg);
    const std::vector<FilterFunctionT<psp::Specification>> filter_functions =
        get_filter_functions(original_spec, global_sat_checker(),
                             cfg.runtime.max_scoring_failure_rate,
                             cfg.filters.assumption_vacuity);
    std::vector<Scored<psp::Specification>> population =
        psp::original_population(original_spec, fitness_function,
                                 cfg.genetic.population_size);

    announce_seed(effective_seed);

    // Started after the seed population is scored, as on FRETISH.
    SearchBudget budget(cfg.genetic, std::chrono::steady_clock::now());
    const termination::SearchScope search_scope(budget);
    try {
        const std::unique_ptr<StreamingMaximalFilter<psp::Specification>>
            stream = make_maximal_stream(original_spec, cfg, output_dir);
        RepairAccumulator<psp::Specification> accumulator =
            make_repair_accumulator<psp::Specification>(
                output_dir, ".psp", psp::write_specification, budget,
                stream.get());
        // As on FRETISH.
        open_repair_file(output_dir + "/original.slots.tsv")
            << write_structured_slots(original_spec);
        accumulator.with_sidecar(".slots.tsv",
                                 [](const psp::Specification& spec) {
                                     return write_structured_slots(spec);
                                 });
        SearchResult<psp::Specification> evolved = run_generations(
            cfg, std::move(population), fitness_function, filter_functions,
            random_source, accumulator, budget, &original_spec);
        if (const std::optional<std::size_t> status_index =
                status_objective_index(cfg.fitness)) {
            DemotionStats::final_front =
                final_front_gutting(evolved.population, *status_index);
        }
        RepairTransform<psp::Specification> climb;
        if (cfg.filters.climb_output) {
            // As on FRETISH: each climb result is accumulated like any other
            // gate-passing candidate.
            climb = [&cfg, &original_spec, &accumulator, &budget,
                     accepts = climb_gate<psp::Specification>(
                         cfg, status_objective_of(fitness_function))](
                        const std::vector<psp::Specification>& repairs) {
                std::vector<psp::Specification> climbed = climb_repairs(
                    repairs, original_spec, accepts, cfg.filters.climb_orders,
                    cfg.filters.climb_formula_sites);
                const std::size_t generation = budget.generations() + 1;
                for (const psp::Specification& spec : climbed) {
                    accumulator.insert(spec, generation);
                }
                return climbed;
            };
        }
        const SearchOutput<psp::Specification> output =
            finish_search(cfg, std::move(evolved), accumulator.specifications(),
                          fitness_function, stream.get(),
                          make_maximal_screen(original_spec, cfg), climb);
        psp::write_repairs(output.repairs, original_spec, fitness_function,
                           output_dir);
        print_repair_summary(output.n_realizable, output.repairs.size(),
                             cfg.filters.run_implication, output_dir);
        if (cfg.report.repair_summary) {
            psp::print_repair_changes(original_spec, output.repairs);
        }
        end_run(cfg, output.filter_stats, input_path, output_dir,
                effective_seed, budget, RepairInput::Psp);
    } catch (const std::exception& exc) {
        std::cerr << "fatal: " << exc.what() << "\n";
        return 1;
    }
    return 0;
}
