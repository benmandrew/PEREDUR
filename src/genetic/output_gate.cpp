#include "genetic/output_gate.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bounded_async.hpp"
#include "config.hpp"
#include "filter/correctness.hpp"
#include "filter/implication.hpp"
#include "filter/implication_check.hpp"
#include "filter/streaming_maximal.hpp"
#include "fingerprint/prefilter.hpp"
#include "fitness/status.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/filter_report.hpp"
#include "genetic/generation.hpp"
#include "genetic/pipeline.hpp"
#include "genetic/scored.hpp"
#include "psp/filter.hpp"
#include "psp/fitness.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "solver_calls.hpp"
#include "status_line.hpp"
#include "thread_pool.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/fitness.hpp"
#include "tlsf/specification.hpp"

namespace {

// The grading is the run's on both paths: hard-coding one scale here made a
// run configured `status_grading = "aurus"` score its search on the six-level
// ladder and then judge its output on another. No admission order
// is passed: it changes which queries the MRS walk memoises, never whether the
// top tier is reached.
double gate_status(const Specification& spec, const Config& cfg) {
    return specification_status(
        spec, global_sat_checker(), global_real_checker(),
        cfg.fitness.status_grading, {}, ComponentCheck::Included,
        cfg.runtime.mrs_speculation_depth);
}

double gate_status(const tlsf::Specification& spec, const Config& cfg) {
    return tlsf_status(spec, cfg);
}

double gate_status(const psp::Specification& spec, const Config& cfg) {
    return psp::specification_status(
        spec, global_sat_checker(), global_real_checker(),
        cfg.fitness.status_grading, {}, ComponentCheck::Included,
        cfg.runtime.mrs_speculation_depth, nullptr);
}

// The correctness checks, built once. Their predicates capture the global
// checkers, which outlive every caller.
// One table per setting of filters.assumption_vacuity, since a test may run
// the gate under both.
template <typename Spec>
const std::vector<CorrectnessCheckT<Spec>>& gate_checks(
    bool assumption_vacuity) {
    static const std::vector<CorrectnessCheckT<Spec>> with =
        correctness_checks<Spec>(global_sat_checker(), global_real_checker(),
                                 true);
    static const std::vector<CorrectnessCheckT<Spec>> without =
        correctness_checks<Spec>(global_sat_checker(), global_real_checker(),
                                 false);
    return assumption_vacuity ? with : without;
}

}  // namespace

// Elites and the seed population reach this unscreened, and the per-generation
// flags can turn any correctness check off outright, so the whole table is
// re-applied here, unconditionally: those flags tune search pressure, never
// output correctness.
//
// Status leads. Most of a final population is unrealizable, and status is a
// scored objective, so its verdict is already memoised for anything the last
// generation scored, whereas the checks behind it are only warm where their
// per-generation stage ran.
template <typename Spec>
bool passes_output_gate(const Spec& spec, const Config& cfg,
                        const FitnessFunctionT<Spec>& status) {
    return (status ? status(spec) : gate_status(spec, cfg)) == 1.0 &&
           !first_failing_check(
                spec, gate_checks<Spec>(cfg.filters.assumption_vacuity))
                .has_value();
}

template <typename Spec>
std::vector<char> gate_verdicts(const std::vector<Scored<Spec>>& population,
                                const Config& cfg,
                                const FitnessFunctionT<Spec>& status) {
    // Each status check is an `ltlsynt` query and the whole population is
    // checked, so a serial sweep here costs a subprocess per distinct
    // candidate.
    const SolverCallScope scope(SolverMechanism::OutputGate);
    const std::size_t max_in_flight = dispatch_window();
    std::vector<char> keep(population.size(), 0);
    if (max_in_flight <= 1) {
        for (std::size_t idx = 0; idx < population.size(); ++idx) {
            keep[idx] =
                passes_output_gate(population[idx].specification, cfg, status)
                    ? 1
                    : 0;
        }
    } else {
        run_bounded_async(
            population.size(), max_in_flight,
            [&population, &cfg, &status](std::size_t idx) {
                return [&spec = population[idx].specification, &cfg, &status] {
                    return passes_output_gate(spec, cfg, status);
                };
            },
            [&keep](std::size_t idx, bool realizable) {
                keep[idx] = realizable ? 1 : 0;
            });
    }
    return keep;
}

// Not free: nothing else in a generation asks the gate, so this sweep is a
// solver call per candidate, memoised from scoring.
template <typename Spec>
std::size_t accumulate_gate_passing(const std::vector<Scored<Spec>>& population,
                                    const Config& cfg, std::size_t generation,
                                    RepairAccumulator<Spec>& accumulator,
                                    const FitnessFunctionT<Spec>& status) {
    const std::vector<char> keep = gate_verdicts(population, cfg, status);
    std::size_t n_gate_passing = 0;
    for (std::size_t idx = 0; idx < population.size(); ++idx) {
        if (keep[idx] != 0) {
            ++n_gate_passing;
            accumulator.insert(population[idx].specification, generation);
        }
    }
    return n_gate_passing;
}

namespace {

// The rules the stream and the screen share.
template <typename Spec>
MaximalStreamRules<Spec> maximal_rules(const Spec& original,
                                       const Config& cfg) {
    MaximalStreamRules<Spec> rules;
    rules.implies = [order = cfg.filters.implication_order](
                        const Spec& lhs, const Spec& rhs,
                        SatisfiabilityChecker& checker) {
        return implication_verdict(lhs, rhs, checker, order).value_or(false);
    };
    rules.similarity = syntactic_similarity_key(original, cfg);
    // On the background queue with the stream's own checks, so its black
    // calls never hold up the search's regions.
    rules.fingerprints = [order = cfg.filters.implication_order](
                             const std::vector<Spec>& specs) {
        return fingerprint::prefilter::fingerprints_of(
            specs, order, TaskPriority::Background);
    };
    return rules;
}

}  // namespace

template <typename Spec>
std::unique_ptr<StreamingMaximalFilter<Spec>> make_maximal_stream(
    const Spec& original, const Config& cfg, const std::string& output_dir) {
    if (!implication_streams(cfg.filters)) {
        return nullptr;
    }
    // The coordinator takes the tag in force when it starts.
    const SolverCallScope scope(SolverMechanism::ImplicationStream);
    return std::make_unique<StreamingMaximalFilter<Spec>>(
        cfg.runtime, maximal_rules(original, cfg),
        (std::filesystem::path(output_dir) /
         AccumulatedRepairWriter::k_subdirectory / "maximal.tsv")
            .string());
}

// A stream of its own per call, with no listing, so the screen shares the
// stream's checks, prefilter and equivalence tie-break without reading
// anything the accumulator pushed.
template <typename Spec>
MaximalScreen<Spec> make_maximal_screen(const Spec& original,
                                        const Config& cfg) {
    if (!cfg.filters.run_implication) {
        return {};
    }
    return [runtime = cfg.runtime, rules = maximal_rules(original, cfg)](
               const std::vector<Spec>& specs) {
        const SolverCallScope scope(SolverMechanism::ImplicationFilter);
        StreamingMaximalFilter<Spec> filter(runtime, rules, {},
                                            MaximalStreamStats::Keep);
        for (const Spec& spec : specs) {
            filter.push(spec, {});
        }
        return filter.finish();
    };
}

namespace {

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         start)
        .count();
}

// The committed line of the implication filter. @p elapsed is the time the run
// waited on it after the search, the climb left out: the output screens, or
// the stream's batches still queued, its earlier ones having run during the
// search. The counters cover both the stream and the screens.
void print_implication_summary(double elapsed) {
    if (stdout_is_tty()) {
        std::cout << "\r\033[K";
    }
    std::cout << "Implication filter: 100%  " << std::fixed
              << std::setprecision(2) << elapsed << "s  ("
              << ImplicationFilterStats::n_comparisons << " cmp, "
              << ImplicationFilterStats::n_skipped << " skip, "
              << ImplicationFilterStats::n_duplicates << " dup, "
              << ImplicationFilterStats::n_equivalent_collapsed << " equiv, "
              << ImplicationFilterStats::n_timeouts << " timeout, "
              << ImplicationFilterStats::n_fingerprint_refuted << " refuted, "
              << ImplicationFilterStats::n_model_refuted << " by model)\n";
}

template <typename Spec>
std::vector<Spec> distinct_of(const std::vector<Spec>& specs) {
    std::unordered_set<Spec> seen;
    std::vector<Spec> distinct;
    for (const Spec& spec : specs) {
        if (seen.insert(spec).second) {
            distinct.push_back(spec);
        }
    }
    return distinct;
}

}  // namespace

template <typename Spec>
OutputSelection<Spec> select_output(const std::vector<Spec>& realizable,
                                    const MaximalScreen<Spec>& screen,
                                    const RepairTransform<Spec>& climb,
                                    std::vector<FilterRunStats>& stats) {
    const auto reduce = [&screen, &stats](const std::vector<Spec>& specs,
                                          const std::string& prefix) {
        std::vector<Spec> distinct = distinct_of(specs);
        stats.push_back({prefix + "dedup", specs.size(), distinct.size()});
        if (!screen) {
            return distinct;
        }
        std::vector<Spec> maximal = screen(distinct);
        stats.push_back(
            {prefix + "implication", distinct.size(), maximal.size()});
        return maximal;
    };
    OutputSelection<Spec> selection;
    std::vector<Spec> maximal = reduce(realizable, "final/");
    if (!climb) {
        selection.repairs = std::move(maximal);
        return selection;
    }
    selection.climbed = climb(maximal);
    stats.push_back({"final/climb", maximal.size(), selection.climbed.size()});
    std::vector<Spec> candidates = selection.climbed;
    if (screen) {
        candidates.insert(candidates.end(), maximal.begin(), maximal.end());
    }
    selection.repairs = reduce(candidates, "final/climb/");
    return selection;
}

template <typename Spec>
SearchOutput<Spec> finish_search(
    const Config& cfg, SearchResult<Spec> searched,
    const std::vector<Spec>& accumulated,
    const AggregateWeightedFitnessFunctionT<Spec>& fitness,
    StreamingMaximalFilter<Spec>* stream, const MaximalScreen<Spec>& screen,
    const RepairTransform<Spec>& climb) {
    const auto started = std::chrono::steady_clock::now();
    // The per-generation filters screen only offspring, and elites bypass
    // them, so the final population is gated here whatever the search did.
    const std::vector<Scored<Spec>>& population = searched.population;
    const std::vector<char> keep =
        gate_verdicts(population, cfg, status_objective_of(fitness));
    std::vector<Spec> realizable;
    for (std::size_t idx = 0; idx < population.size(); ++idx) {
        if (keep[idx] != 0) {
            realizable.push_back(population[idx].specification);
        }
    }
    OutputTailStats::wall_s += seconds_since(started);
    return finish_gated(cfg, realizable, std::move(searched.filter_stats),
                        accumulated, fitness, stream, screen, climb);
}

template <typename Spec>
SearchOutput<Spec> finish_gated(
    const Config& cfg, const std::vector<Spec>& realizable,
    std::vector<FilterRunStats> filter_stats,
    const std::vector<Spec>& accumulated,
    const AggregateWeightedFitnessFunctionT<Spec>& fitness,
    StreamingMaximalFilter<Spec>* stream, const MaximalScreen<Spec>& screen,
    const RepairTransform<Spec>& climb) {
    const auto started = std::chrono::steady_clock::now();
    // The output is the maximal set of the gated members and every
    // accumulated repair, with only its maximal members climbed. The
    // accumulated repairs the final population lost are counted before the
    // climb adds to the accumulator.
    const std::unordered_set<Spec> held(realizable.begin(), realizable.end());
    std::vector<Spec> lost;
    {
        std::unordered_set<Spec> seen;
        for (const Spec& spec : accumulated) {
            if (held.count(spec) == 0 && seen.insert(spec).second) {
                lost.push_back(spec);
            }
        }
    }
    AccumulatorStats::n_contributed += lost.size();

    SearchOutput<Spec> output;
    output.filter_stats = std::move(filter_stats);
    std::vector<Spec> repairs;
    if (stream != nullptr) {
        // The stream already holds every accumulated repair, so its maximal
        // set is the union's, and the climbed results it receives through the
        // accumulator merge into the same set: what it finishes on is the
        // output, with nothing screened twice. Every generation accumulates
        // its gate-passing members, so pushing them adds only what a search
        // with no generation never accumulated.
        for (const Spec& spec : realizable) {
            stream->push(spec, {});
        }
        // Taken with the climb off too, so that every run lists the output
        // a run without the climb writes, and splits its wait the same way.
        auto waited_from = std::chrono::steady_clock::now();
        const std::vector<Spec> maximal = stream->snapshot(k_preclimb_listing);
        const double waited_before = seconds_since(waited_from);
        if (climb) {
            const std::vector<Spec> climbed = climb(maximal);
            output.filter_stats.push_back(
                {"final/climb", maximal.size(), climbed.size()});
            // Already pushed where the climb accumulates them, which the
            // stream's deduplication makes harmless.
            for (const Spec& spec : climbed) {
                stream->push(spec, {});
            }
        }
        waited_from = std::chrono::steady_clock::now();
        repairs = stream->finish();
        const double waited_after = seconds_since(waited_from);
        OutputTailStats::wait_pre_climb_s += waited_before;
        OutputTailStats::wait_post_climb_s += waited_after;
        const MaximalStreamCounts& counts = stream->counts();
        output.filter_stats.push_back(
            {"final/implication", counts.n_distinct, repairs.size()});
        output.n_realizable = counts.n_distinct;
        print_implication_summary(waited_before + waited_after);
    } else {
        std::vector<Spec> candidates = realizable;
        candidates.insert(candidates.end(), lost.begin(), lost.end());
        double waited = 0.0;
        bool first_screen = true;
        MaximalScreen<Spec> timed;
        if (screen) {
            // The first call screens M, which the climb starts from; any
            // later one screens the climbed results.
            timed = [&screen, &waited,
                     &first_screen](const std::vector<Spec>& specs) {
                const auto screen_start = std::chrono::steady_clock::now();
                std::vector<Spec> maximal = screen(specs);
                const double elapsed = seconds_since(screen_start);
                waited += elapsed;
                (first_screen ? OutputTailStats::wait_pre_climb_s
                              : OutputTailStats::wait_post_climb_s) += elapsed;
                first_screen = false;
                return maximal;
            };
        }
        OutputSelection<Spec> selection =
            select_output(candidates, timed, climb, output.filter_stats);
        repairs = std::move(selection.repairs);
        std::unordered_set<Spec> found(candidates.begin(), candidates.end());
        found.insert(selection.climbed.begin(), selection.climbed.end());
        output.n_realizable = found.size();
        if (screen) {
            print_implication_summary(waited);
        }
    }

    // Serial on purpose: every repair was scored during the search, so each
    // rescore is a cache hit, and fanning it out would nest solver dispatch
    // inside solver dispatch for nothing.
    output.repairs.reserve(repairs.size());
    for (Spec& spec : repairs) {
        auto [record, scalar] = fitness.record_and_fitness(spec);
        Scored<Spec> scored;
        scored.specification = std::move(spec);
        scored.fitness = scalar;
        scored.objectives = std::move(record.values);
        scored.refused_guarantees = std::move(record.refused);
        output.repairs.push_back(std::move(scored));
    }
    order_population(cfg, output.repairs);
    OutputTailStats::wall_s += seconds_since(started);
    return output;
}

void print_repair_summary(std::size_t n_realizable, std::size_t n_written,
                          bool implication_filter_run,
                          const std::string& output_dir) {
    std::cout << "Realizable specifications: " << n_realizable;
    if (implication_filter_run) {
        std::cout << " (" << n_written << " maximal";
        // The sweep short-circuits, so a class of k members produces exactly
        // k-1 collapse events: this is the number of repairs that were the
        // same repair written another way, which no other figure reports.
        const std::size_t collapsed =
            ImplicationFilterStats::n_equivalent_collapsed.load(
                std::memory_order_relaxed);
        if (collapsed > 0) {
            std::cout << ", " << collapsed << " equivalent";
        }
        std::cout << ")";
    }
    // Only when something was written: the line otherwise names an output
    // directory that the run left empty, which reads as success.
    if (n_written > 0) {
        std::cout << ", written to " << output_dir << "/";
    }
    std::cout << "\n";
}

template bool passes_output_gate(const Specification&, const Config&,
                                 const FitnessFunctionT<Specification>&);
template bool passes_output_gate(const tlsf::Specification&, const Config&,
                                 const FitnessFunctionT<tlsf::Specification>&);
template std::vector<char> gate_verdicts(
    const std::vector<Scored<Specification>>&, const Config&,
    const FitnessFunctionT<Specification>&);
template std::vector<char> gate_verdicts(
    const std::vector<Scored<tlsf::Specification>>&, const Config&,
    const FitnessFunctionT<tlsf::Specification>&);
template std::size_t accumulate_gate_passing(
    const std::vector<Scored<Specification>>&, const Config&, std::size_t,
    RepairAccumulator<Specification>&, const FitnessFunctionT<Specification>&);
template std::size_t accumulate_gate_passing(
    const std::vector<Scored<tlsf::Specification>>&, const Config&, std::size_t,
    RepairAccumulator<tlsf::Specification>&,
    const FitnessFunctionT<tlsf::Specification>&);
template std::unique_ptr<StreamingMaximalFilter<Specification>>
make_maximal_stream(const Specification&, const Config&, const std::string&);
template std::unique_ptr<StreamingMaximalFilter<tlsf::Specification>>
make_maximal_stream(const tlsf::Specification&, const Config&,
                    const std::string&);
template MaximalScreen<Specification> make_maximal_screen(const Specification&,
                                                          const Config&);
template MaximalScreen<tlsf::Specification> make_maximal_screen(
    const tlsf::Specification&, const Config&);
template OutputSelection<Specification> select_output(
    const std::vector<Specification>&, const MaximalScreen<Specification>&,
    const RepairTransform<Specification>&, std::vector<FilterRunStats>&);
template OutputSelection<tlsf::Specification> select_output(
    const std::vector<tlsf::Specification>&,
    const MaximalScreen<tlsf::Specification>&,
    const RepairTransform<tlsf::Specification>&, std::vector<FilterRunStats>&);
template SearchOutput<Specification> finish_search(
    const Config&, SearchResult<Specification>,
    const std::vector<Specification>&,
    const AggregateWeightedFitnessFunctionT<Specification>&,
    StreamingMaximalFilter<Specification>*, const MaximalScreen<Specification>&,
    const RepairTransform<Specification>&);
template SearchOutput<tlsf::Specification> finish_search(
    const Config&, SearchResult<tlsf::Specification>,
    const std::vector<tlsf::Specification>&,
    const AggregateWeightedFitnessFunctionT<tlsf::Specification>&,
    StreamingMaximalFilter<tlsf::Specification>*,
    const MaximalScreen<tlsf::Specification>&,
    const RepairTransform<tlsf::Specification>&);
template SearchOutput<Specification> finish_gated(
    const Config&, const std::vector<Specification>&,
    std::vector<FilterRunStats>, const std::vector<Specification>&,
    const AggregateWeightedFitnessFunctionT<Specification>&,
    StreamingMaximalFilter<Specification>*, const MaximalScreen<Specification>&,
    const RepairTransform<Specification>&);
template SearchOutput<tlsf::Specification> finish_gated(
    const Config&, const std::vector<tlsf::Specification>&,
    std::vector<FilterRunStats>, const std::vector<tlsf::Specification>&,
    const AggregateWeightedFitnessFunctionT<tlsf::Specification>&,
    StreamingMaximalFilter<tlsf::Specification>*,
    const MaximalScreen<tlsf::Specification>&,
    const RepairTransform<tlsf::Specification>&);
template bool passes_output_gate(const psp::Specification&, const Config&,
                                 const FitnessFunctionT<psp::Specification>&);
template std::vector<char> gate_verdicts(
    const std::vector<Scored<psp::Specification>>&, const Config&,
    const FitnessFunctionT<psp::Specification>&);
template std::size_t accumulate_gate_passing(
    const std::vector<Scored<psp::Specification>>&, const Config&, std::size_t,
    RepairAccumulator<psp::Specification>&,
    const FitnessFunctionT<psp::Specification>&);
template std::unique_ptr<StreamingMaximalFilter<psp::Specification>>
make_maximal_stream(const psp::Specification&, const Config&,
                    const std::string&);
template MaximalScreen<psp::Specification> make_maximal_screen(
    const psp::Specification&, const Config&);
template OutputSelection<psp::Specification> select_output(
    const std::vector<psp::Specification>&,
    const MaximalScreen<psp::Specification>&,
    const RepairTransform<psp::Specification>&, std::vector<FilterRunStats>&);
template SearchOutput<psp::Specification> finish_search(
    const Config&, SearchResult<psp::Specification>,
    const std::vector<psp::Specification>&,
    const AggregateWeightedFitnessFunctionT<psp::Specification>&,
    StreamingMaximalFilter<psp::Specification>*,
    const MaximalScreen<psp::Specification>&,
    const RepairTransform<psp::Specification>&);
template SearchOutput<psp::Specification> finish_gated(
    const Config&, const std::vector<psp::Specification>&,
    std::vector<FilterRunStats>, const std::vector<psp::Specification>&,
    const AggregateWeightedFitnessFunctionT<psp::Specification>&,
    StreamingMaximalFilter<psp::Specification>*,
    const MaximalScreen<psp::Specification>&,
    const RepairTransform<psp::Specification>&);
