#pragma once

// The output gate both front ends judge their repairs by, the streaming final
// screen fed from what it admits, and the post-search tail built on both.
// Instantiated for Specification and tlsf::Specification.

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "filter/streaming_maximal.hpp"
#include "fitness/function.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/filter_report.hpp"
#include "genetic/pipeline.hpp"
#include "genetic/scored.hpp"

// True if @p spec counts as a repair: its status on cfg.fitness.status_grading
// is the top tier and it passes every correctness-table row.
//
// @p status, where given, grades the status in place of the gate's own call.
// It is the run's status objective, which under MRS grading walks the parts in
// the run's admission order. The gate's own call walks in index order, and so
// asks ltlsynt about subsets scoring never asked about; replaying the scoring
// walk instead reads every verdict back from RealizabilityChecker's memo. Both
// walks reach the top tier exactly when the whole guarantee side passes, so
// the verdict differs only where a query timed out in one walk and not the
// other.
template <typename Spec>
bool passes_output_gate(const Spec& spec, const Config& cfg,
                        const FitnessFunctionT<Spec>& status = nullptr);

// The objective named "status" in @p fitness, or empty where the run gives
// status no weight and so registers none.
template <typename Spec>
FitnessFunctionT<Spec> status_objective_of(
    const AggregateWeightedFitnessFunctionT<Spec>& fitness) {
    for (const WeightedFitnessFunctionT<Spec>& objective : fitness) {
        if (objective.name == "status") {
            return objective.function;
        }
    }
    return nullptr;
}

// passes_output_gate of every population entry, by index, one byte per
// candidate. Evaluated concurrently, and the verdicts are collected by index,
// so the answer does not depend on how the queries interleaved.
template <typename Spec>
std::vector<char> gate_verdicts(const std::vector<Scored<Spec>>& population,
                                const Config& cfg,
                                const FitnessFunctionT<Spec>& status = nullptr);

// Offers every entry of @p population whose byte in @p keep (gate_verdicts)
// is set to @p accumulator, in population order, and returns how many were.
template <typename Spec>
std::size_t accumulate_kept(const std::vector<Scored<Spec>>& population,
                            const std::vector<char>& keep,
                            std::size_t generation,
                            RepairAccumulator<Spec>& accumulator) {
    std::size_t n_gate_passing = 0;
    for (std::size_t idx = 0; idx < population.size(); ++idx) {
        if (keep[idx] != 0) {
            ++n_gate_passing;
            accumulator.insert(population[idx].specification, generation);
        }
    }
    return n_gate_passing;
}

// Offers every gate-passing entry of @p population to @p accumulator, in
// population order, and returns how many passed.
template <typename Spec>
std::size_t accumulate_gate_passing(
    const std::vector<Scored<Spec>>& population, const Config& cfg,
    std::size_t generation, RepairAccumulator<Spec>& accumulator,
    const FitnessFunctionT<Spec>& status = nullptr);

// The implication filter run during the search over everything the
// accumulator collects, or null where implication_streams(cfg) is false. It
// keeps `accumulated/maximal.tsv`, and finish_gated takes the run's maximal
// set from it with snapshot(), since every gated member is also accumulated
// and so the stream holds the maximal elements of the accumulator and the
// final population together.
template <typename Spec>
std::unique_ptr<StreamingMaximalFilter<Spec>> make_maximal_stream(
    const Spec& original, const Config& cfg, const std::string& output_dir);

// Keeps the maximal members of its input under implication, in input order,
// deduplicated. One equivalence class keeps one member, as the implication
// filter keeps one.
template <typename Spec>
using MaximalScreen =
    std::function<std::vector<Spec>(const std::vector<Spec>&)>;

// The final filters' implication screen, or empty where
// cfg.filters.run_implication is off. Each call sweeps its input afresh, with
// the stream's rules and checker settings, and adds its work to
// ImplicationFilterStats rather than resetting them.
template <typename Spec>
MaximalScreen<Spec> make_maximal_screen(const Spec& original,
                                        const Config& cfg);

// How long the post-search tail took, for run.json.
struct OutputTailStats {
    // Wall-clock seconds in finish_search: gating the final population, the
    // final filters, the climb where there is one, the wait for the
    // implication stream and the rescore. Written by the driver's thread
    // alone.
    inline static double wall_s{0.0};
    // Of wall_s, the seconds spent waiting for the implication filter: for
    // the maximal set the climb starts from, and then for it to merge the
    // climbed results and finish. Without a stream, the first screen and the
    // screens after the climb. With the climb off the second is the finish
    // alone. Written by the driver's thread alone.
    inline static double wait_pre_climb_s{0.0};
    inline static double wait_post_climb_s{0.0};
};

// What one search leaves behind: the final population, and each
// per-generation filter's in/out totals summed over every generation.
template <typename Spec>
struct SearchResult {
    std::vector<Scored<Spec>> population;
    std::vector<FilterRunStats> filter_stats;
};

template <typename Spec>
struct SearchOutput {
    // The repairs to write, scored and ordered best-first under
    // cfg.genetic.selection_scheme, which is the order repair_N numbers them
    // in.
    std::vector<Scored<Spec>> repairs;
    // Distinct gate-passing specifications the run found: the accumulated
    // ones, the final population's and the climb's. A statistic only; the
    // repairs are the maximal elements of the first two, climbed.
    std::size_t n_realizable = 0;
    // The search's per-generation filter rows, then one per final filter, for
    // the filter report.
    std::vector<FilterRunStats> filter_stats;
};

// What the climb makes of the repairs it is given.
// The FRETISH output climb (genetic/climb.hpp) is the one there is.
template <typename Spec>
using RepairTransform =
    std::function<std::vector<Spec>(const std::vector<Spec>&)>;

// The final filters over the gated repairs @p realizable, and what the climb
// made of them.
template <typename Spec>
struct OutputSelection {
    std::vector<Spec> repairs;
    // Empty where there is no climb.
    std::vector<Spec> climbed;
};

// Deduplicates @p realizable and reduces it to its maximal members through
// @p screen, where that is non-empty. Where @p climb is non-empty, it climbs
// those members alone and filters again, the climbed results first and the
// members they came from after them: two climbs can reach one repair, or one
// stop below another. With @p screen, a member stays only where no climbed
// result was proved to imply it, which every climbed result does of its own
// member by rule, so a member outlives its climb only through a timed-out
// check. Without @p screen the climbed results replace the members, as there
// is nothing to prove them stronger. Appends a filter-report row per screen
// to @p stats.
template <typename Spec>
OutputSelection<Spec> select_output(const std::vector<Spec>& realizable,
                                    const MaximalScreen<Spec>& screen,
                                    const RepairTransform<Spec>& climb,
                                    std::vector<FilterRunStats>& stats);

// The post-search tail both front ends run: gates the population @p searched
// ended on and passes what passes to finish_gated.
template <typename Spec>
SearchOutput<Spec> finish_search(
    const Config& cfg, SearchResult<Spec> searched,
    const std::vector<Spec>& accumulated,
    const AggregateWeightedFitnessFunctionT<Spec>& fitness,
    StreamingMaximalFilter<Spec>* stream, const MaximalScreen<Spec>& screen,
    const RepairTransform<Spec>& climb = {});

// The tail after the gate. The output is the maximal set of M, @p realizable
// together with the @p accumulated repairs it lacks (counted in
// AccumulatorStats::n_contributed), with only its maximal members climbed.
// Where @p stream is non-null, it already holds the accumulated repairs:
// @p realizable is pushed into it, its snapshot() is what @p climb starts
// from, the climbed results are pushed after, and what finish() returns is
// the output, which also completes maximal.tsv. Without a stream,
// select_output screens M with @p screen and climbs its maximal members. The
// tail then scores and orders the repairs. @p filter_stats are the search's
// rows, which the final filters' rows follow.
template <typename Spec>
SearchOutput<Spec> finish_gated(
    const Config& cfg, const std::vector<Spec>& realizable,
    std::vector<FilterRunStats> filter_stats,
    const std::vector<Spec>& accumulated,
    const AggregateWeightedFitnessFunctionT<Spec>& fitness,
    StreamingMaximalFilter<Spec>* stream, const MaximalScreen<Spec>& screen,
    const RepairTransform<Spec>& climb = {});

// The closing line: how many realizable specifications the run found, how
// many repairs it wrote and how many equivalent pairs collapsed when the
// implication filter ran, and where they were written.
void print_repair_summary(std::size_t n_realizable, std::size_t n_written,
                          bool implication_filter_run,
                          const std::string& output_dir);

// The accumulator a run collects gate-passing repairs into: each one is
// written under `<output_dir>/accumulated/` as @p render makes it, with
// @p extension, stamped with @p budget's elapsed time, and then pushed into
// @p stream when there is one. @p render is the serialiser the path writes
// repair_N through, so an accumulated file is a specification document and
// nothing else -- these are gate-passing candidates, not the run's filtered
// output.
template <typename Spec>
RepairAccumulator<Spec> make_repair_accumulator(
    const std::string& output_dir, const std::string& extension,
    typename RepairAccumulator<Spec>::Render render, const SearchBudget& budget,
    StreamingMaximalFilter<Spec>* stream) {
    typename RepairAccumulator<Spec>::Sink sink;
    if (stream != nullptr) {
        sink = [stream](const Spec& spec, const std::string& name) {
            stream->push(spec, name);
        };
    }
    return RepairAccumulator<Spec>(
        AccumulatedRepairWriter(output_dir, extension,
                                [&budget] { return budget.elapsed_s(); }),
        std::move(render), std::move(sink));
}
