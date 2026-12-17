#pragma once

// The generation loop both front ends run: breed, filter, score and select
// once per generation, then report the generation on the status line and offer
// its gate-passing candidates to the accumulator.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "fitness/function.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/deadline.hpp"
#include "genetic/diversity.hpp"
#include "genetic/filter_report.hpp"
#include "genetic/generation.hpp"
#include "genetic/output_gate.hpp"
#include "genetic/pipeline.hpp"
#include "genetic/random_source.hpp"
#include "genetic/scored.hpp"
#include "runner/process.hpp"
#include "status_line.hpp"

// Each generation breeds `selection` offspring and carries the best `elitism`
// parents over verbatim. Unlike selection, elitism has no floor of 1, so a
// small population or rate can legitimately yield no elites; the config
// guarantees elitism_rate < selection_rate, keeping it below `selection`.
struct GenerationSizes {
    std::size_t selection;
    std::size_t elitism;
};

inline GenerationSizes generation_sizes(const Config& cfg,
                                        std::size_t population_size) {
    const auto size = static_cast<double>(population_size);
    return {std::max(std::size_t{1}, static_cast<std::size_t>(
                                         size * cfg.genetic.selection_rate)),
            static_cast<std::size_t>(size * cfg.genetic.elitism_rate)};
}

namespace generation_loop_detail {

inline std::string format_fixed(double value, int precision) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision) << value;
    return oss.str();
}

inline double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         start)
        .count();
}

}  // namespace generation_loop_detail

// Runs up to cfg.genetic.generations generations from @p population, stopping
// early once @p budget is spent. Every generation's gate-passing candidates go
// to
// @p accumulator. @p original, where given, is lent to breeding.
//
// Under an active RunDeadline the search runs inside its RunCancelScope. At
// the stop time every exec the generation has in flight is killed, and the
// generation is discarded before anything of it is kept: the population, the
// filter counts and the accumulator are those of the last generation that
// completed, including its gate sweep.
template <typename Spec>
SearchResult<Spec> run_generations(
    const Config& cfg, std::vector<Scored<Spec>> population,
    const AggregateWeightedFitnessFunctionT<Spec>& fitness,
    const std::vector<FilterFunctionT<Spec>>& filters,
    const RandomSource& random_source, RepairAccumulator<Spec>& accumulator,
    SearchBudget& budget, const Spec* original = nullptr) {
    using generation_loop_detail::format_fixed;
    using generation_loop_detail::seconds_since;

    // Each filter records the last generation's in/out sizes in its own
    // counters, which are added here to one running row per filter.
    std::vector<FilterRunStats> filter_stats;
    filter_stats.reserve(filters.size() + 1);
    for (const FilterFunctionT<Spec>& filter : filters) {
        filter_stats.push_back({filter.name(), 0, 0});
    }
    // The parent-verdict stage is a pipeline stage rather than a filter, since
    // it reads where each offspring came from, so its row is gathered from the
    // stage observer.
    FilterRunStats parent_verdict{k_parent_verdict_stage, 0, 0};
    const StageObserver observe =
        [&parent_verdict](const StageObservation& stage) {
            if (stage.name == k_parent_verdict_stage) {
                parent_verdict.total_in += stage.n_in;
                parent_verdict.total_out += stage.n_out;
            }
        };

    StatusLine status;
    const std::size_t col_gen = status.add("gen");
    // Transient: within-generation progress is the reason the line updates at
    // all, and reads 100% on every committed line by construction.
    const std::size_t col_pct = status.add("%", true);
    const std::size_t col_time = status.add("time");
    const std::size_t col_best = status.add("best");
    const std::size_t col_real = status.add("real");

    // Sized on cfg.genetic.population_size, the seed population's size. Which
    // candidates count as "best" is not truncation on the weighted scalar:
    // order_population applies cfg.genetic.selection_scheme.
    const GenerationSizes sizes =
        generation_sizes(cfg, cfg.genetic.population_size);
    const std::string total_str = std::to_string(cfg.genetic.generations);
    const FitnessFunctionT<Spec> gate_status = status_objective_of(fitness);
    // Read by the diversity keys alone, and inert with each of them off.
    DiversityStateOf<Spec> diversity_state(&accumulator.specifications());
    DiversityStateOf<Spec>* diversity = &diversity_state;
    const RunDeadline* deadline = RunDeadline::current();
    std::optional<RunCancelScope> cancel_scope;
    if (deadline != nullptr) {
        cancel_scope.emplace(&deadline->stop_flag());
    }
    for (std::size_t gen = 1; gen <= cfg.genetic.generations; ++gen) {
        // Checked before the generation as well as between offspring, matching
        // checkTermination() at the head of AuRUS's evolve(count) loop. Without
        // it a spent budget still pays for a generation of filtering, scoring
        // and selection over an offspring set breeding left empty.
        if (budget.active() && budget.exhausted()) {
            break;
        }
        if (deadline != nullptr && deadline->stop_reached()) {
            DeadlineStats::stopped_search = true;
            break;
        }
        const auto start = std::chrono::steady_clock::now();
        status.set(col_gen, std::to_string(gen) + "/" + total_str);
        const auto on_progress = [&](std::size_t done, std::size_t total) {
            status.set(col_pct, std::to_string(done * 100 / total) + "%");
            status.set(col_time, format_fixed(seconds_since(start), 2) + "s");
            status.render();
        };
        std::vector<Scored<Spec>> next;
        std::vector<char> keep;
        try {
            next = evolve_generation(cfg, population, sizes.selection,
                                     sizes.elitism, fitness, filters,
                                     random_source, on_progress, observe,
                                     &budget, original, diversity);
            // Every verdict is in before any candidate is accumulated, so a
            // cancelled sweep accumulates nothing.
            keep = gate_verdicts(next, cfg, gate_status);
        } catch (const ExecCancelled&) {
            if (deadline == nullptr) {
                throw;
            }
            DeadlineStats::stopped_search = true;
            DeadlineStats::discarded_generation = gen;
            DeadlineStats::discarded_s = seconds_since(start);
            DeadlineStats::cancel_latency_s = deadline->since_stop_s();
            status.set(col_time,
                       format_fixed(DeadlineStats::discarded_s, 2) + "s");
            status.set(col_real, "discarded at the deadline");
            status.finish();
            break;
        }
        population = std::move(next);
        budget.count_generation();
        for (std::size_t k = 0; k < filters.size(); ++k) {
            filter_stats[k].total_in += filters[k].n_in();
            filter_stats[k].total_out += filters[k].n_out();
        }

        // The maximum, not front(): under NSGA-II the population is ordered by
        // front rank and crowding distance, so the leading individual need not
        // hold the highest weighted scalar. Reporting it as "best" put a
        // number below the mean beside it, and one that fell between
        // generations while the search was still improving.
        double best = 0.0;
        for (const Scored<Spec>& cand : population) {
            best = std::max(best, cand.fitness);
        }
        const std::size_t n_real =
            accumulate_kept(population, keep, gen, accumulator);

        const double elapsed = seconds_since(start);
        status.set(col_time, format_fixed(elapsed, 2) + "s");
        if (!population.empty()) {
            status.set(col_best, format_fixed(best, 3));
        }
        status.set(col_real, std::to_string(n_real));
        status.finish();
    }
    if (parent_verdict.total_in > 0) {
        // Beside deduplication's row, where the stage runs.
        const auto dedup = std::find_if(
            filter_stats.begin(), filter_stats.end(),
            [](const FilterRunStats& row) { return row.name == "dedup"; });
        filter_stats.insert(
            dedup == filter_stats.end() ? filter_stats.begin() : dedup + 1,
            std::move(parent_verdict));
    }
    return {std::move(population), std::move(filter_stats)};
}
