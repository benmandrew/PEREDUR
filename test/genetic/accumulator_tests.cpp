// Tests over the cross-generation repair accumulator and the output tail
// beside it: that a repair found in an early generation and lost from the
// final population is accumulated but stays out of the output, that the climb
// sees only the maximal gated repairs and its results are filtered again, that
// duplicates collapse, and that each accumulated specification reaches disk as
// it is accumulated rather than at the end of the run.
//
// The gate itself is not exercised here -- it is a `black` and an `ltlsynt`
// sweep, pinned by the `correctness` suite. What these tests stand in for is
// the driver's half: the accumulator sees whatever the gate admitted in each
// generation, and the final collection is the last generation's admissions.
// The implication screen is a stand-in over a fixed order, so no solver runs.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "filter/streaming_maximal.hpp"
#include "fitness/function.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/filter_report.hpp"
#include "genetic/output_gate.hpp"
#include "genetic/scored.hpp"
#include "prop_formula.hpp"
#include "requirement.hpp"
#include "serialisation.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

constexpr std::string_view k_test_suite = "accumulator";

const char* const k_tlsf_spec =
    "INFO { SEMANTICS: Mealy; }\n"
    "MAIN {\n"
    "  INPUTS { r0; }\n"
    "  OUTPUTS { g0; }\n"
    "  GUARANTEE {\n"
    "    G (g0 -> r0);\n"
    "    G F g0;\n"
    "  }\n"
    "}\n";

Specification make_spec(const std::string& response) {
    return Specification(
        {},
        {Requirement{Formula("a"), Formula(response), timing::immediately()}},
        {"a", "b"}, {"x", "y"});
}

bool holds(const std::vector<Specification>& specs, const Specification& spec) {
    return std::any_of(
        specs.begin(), specs.end(),
        [&spec](const Specification& candidate) { return candidate == spec; });
}

// The FRETISH writer as the driver builds it: the serialiser repair_N.json
// goes through, so a tombstoned guarantee is absent rather than flagged.
std::filesystem::path accumulated_dir(const TempDir& dir) {
    return dir.path() / "accumulated";
}

std::string render_json(const Specification& spec) {
    const nlohmann::json jobj = spec;
    return jobj.dump(2) + "\n";
}

RepairAccumulator<Specification> json_accumulator(const TempDir& dir) {
    return RepairAccumulator<Specification>(
        AccumulatedRepairWriter(dir.string(), ".json"), render_json);
}

// The specification files alone. index.tsv sits in the same directory and is
// not one of them, so counting it here would make every count below read one
// too many; it has its own tests.
std::vector<std::filesystem::path> written_files(const TempDir& dir) {
    std::vector<std::filesystem::path> paths;
    if (!std::filesystem::exists(accumulated_dir(dir))) {
        return paths;
    }
    for (const auto& entry :
         std::filesystem::directory_iterator(accumulated_dir(dir))) {
        if (entry.path().filename() == "index.tsv") {
            continue;
        }
        paths.push_back(entry.path());
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

std::vector<std::string> index_rows(const TempDir& dir) {
    std::vector<std::string> rows;
    std::ifstream file(accumulated_dir(dir) / "index.tsv");
    for (std::string line; std::getline(file, line);) {
        rows.push_back(line);
    }
    return rows;
}

AggregateWeightedFitnessFunction constant_fitness() {
    return AggregateWeightedFitnessFunction(
        {{[](const Specification&) { return 0.5; }, 1.0, "constant"}});
}

std::vector<Specification> specifications_of(
    const std::vector<Scored<Specification>>& scored) {
    std::vector<Specification> specs;
    specs.reserve(scored.size());
    for (const Scored<Specification>& entry : scored) {
        specs.push_back(entry.specification);
    }
    return specs;
}

// A stand-in for the implication screen over a fixed order: each pair is
// (stronger, weaker), and a specification is kept unless a stronger one is in
// the same input. Records every input it is given.
struct FixedOrderScreen {
    std::vector<std::pair<Specification, Specification>> stronger_than;
    std::vector<std::vector<Specification>> calls;

    MaximalScreen<Specification> screen() {
        return [this](const std::vector<Specification>& specs) {
            calls.push_back(specs);
            std::vector<Specification> maximal;
            for (const Specification& spec : specs) {
                const bool subsumed = std::any_of(
                    stronger_than.begin(), stronger_than.end(),
                    [&spec, &specs](const auto& pair) {
                        return pair.second == spec && holds(specs, pair.first);
                    });
                if (!subsumed) {
                    maximal.push_back(spec);
                }
            }
            return maximal;
        };
    }
};

// The case the accumulator is merged into the output for: gate-passing in an
// early generation, gone by the last one. It is screened with the final
// population's repairs and written when nothing proves it weaker.
TEST(test_output_keeps_a_repair_the_population_lost) {
    RepairAccumulator<Specification> accumulator;
    const Specification early = make_spec("x");
    const Specification late = make_spec("y");
    accumulator.insert(early, 1);
    accumulator.insert(late, 4);
    const std::size_t contributed_before = AccumulatorStats::n_contributed;
    const SearchOutput<Specification> output = finish_gated<Specification>(
        Config{}, {late}, {}, accumulator.specifications(), constant_fitness(),
        nullptr, MaximalScreen<Specification>{});
    const std::vector<Specification> repairs =
        specifications_of(output.repairs);
    expect(repairs.size() == 2 && holds(repairs, late),
           "accumulator: the final population's repair is emitted");
    expect(holds(repairs, early),
           "accumulator: a repair lost from the final population is "
           "emitted");
    expect(output.n_realizable == 2,
           "accumulator: n_realizable still counts every distinct "
           "gate-passing repair, got " +
               std::to_string(output.n_realizable));
    expect(AccumulatorStats::n_contributed - contributed_before == 1,
           "accumulator: n_contributed counts the one accumulated repair the "
           "final population lost");
    expect(accumulator.specifications().size() == 2,
           "accumulator: the lost repair stays accumulated");
}

// An empty final population still writes what was accumulated. The gate asks
// no solver of an empty population.
TEST(test_empty_population_writes_the_accumulated_repairs) {
    const std::vector<Specification> accumulated = {make_spec("x"),
                                                    make_spec("y")};
    const SearchOutput<Specification> output = finish_search<Specification>(
        Config{}, SearchResult<Specification>{}, accumulated,
        constant_fitness(), nullptr, MaximalScreen<Specification>{});
    expect(output.repairs.size() == 2,
           "accumulator: an empty final population writes the accumulated "
           "repairs, got " +
               std::to_string(output.repairs.size()));
    expect(output.n_realizable == 2,
           "accumulator: the accumulated repairs are still counted");
}

// An accumulated repair the final population proves weaker is screened out
// before the climb, and a population repair weaker than an accumulated one
// likewise: the climb sees the maximal members of the union alone.
TEST(test_union_is_screened_before_the_climb) {
    const Specification held_strong = make_spec("x");
    const Specification lost_weak = make_spec("y");
    const Specification lost_strong = make_spec("z");
    const Specification held_weak = make_spec("w");
    FixedOrderScreen order;
    order.stronger_than = {{held_strong, lost_weak}, {lost_strong, held_weak}};
    std::vector<std::vector<Specification>> climbed_from;
    const RepairTransform<Specification> climb =
        [&climbed_from](const std::vector<Specification>& repairs) {
            climbed_from.push_back(repairs);
            return repairs;
        };
    const SearchOutput<Specification> output = finish_gated<Specification>(
        Config{}, {held_strong, held_weak}, {},
        {lost_weak, held_strong, lost_strong}, constant_fitness(), nullptr,
        order.screen(), climb);
    expect(climbed_from.size() == 1 &&
               climbed_from[0] ==
                   std::vector<Specification>{held_strong, lost_strong},
           "accumulator: the climb receives the union's maximal members");
    const std::vector<Specification> repairs =
        specifications_of(output.repairs);
    expect(repairs.size() == 2 && holds(repairs, held_strong) &&
               holds(repairs, lost_strong),
           "accumulator: the output is the union's maximal members");
}

// With the stream, the climb starts from the stream's maximal set of M, and
// what the stream finishes on, the climbed results merged in, is the output.
TEST(test_stream_gives_the_climb_and_the_output) {
    const Specification held_strong = make_spec("x");
    const Specification held_weak = make_spec("w");
    const Specification lost_strong = make_spec("z");
    const Specification lost_weak = make_spec("y");
    const Specification top = make_spec("t");
    const std::vector<std::pair<Specification, Specification>> stronger_than = {
        {held_strong, lost_weak},
        {lost_strong, held_weak},
        {top, held_strong},
        {top, lost_weak}};
    MaximalStreamRules<Specification> rules;
    rules.implies = [&stronger_than](const Specification& lhs,
                                     const Specification& rhs,
                                     SatisfiabilityChecker&) {
        return std::find(stronger_than.begin(), stronger_than.end(),
                         std::make_pair(lhs, rhs)) != stronger_than.end();
    };
    const Config cfg;
    StreamingMaximalFilter<Specification> stream(cfg.runtime, std::move(rules),
                                                 {});
    const std::vector<Specification> accumulated = {lost_weak, held_strong,
                                                    lost_strong};
    for (const Specification& spec : accumulated) {
        stream.push(spec, {});
    }
    std::vector<std::vector<Specification>> climbed_from;
    const RepairTransform<Specification> climb =
        [&climbed_from, &held_strong,
         &top](const std::vector<Specification>& repairs) {
            climbed_from.push_back(repairs);
            std::vector<Specification> climbed;
            climbed.reserve(repairs.size());
            for (const Specification& spec : repairs) {
                climbed.push_back(spec == held_strong ? top : spec);
            }
            return climbed;
        };
    const SearchOutput<Specification> output = finish_gated<Specification>(
        cfg, {held_strong, held_weak}, {}, accumulated, constant_fitness(),
        &stream, MaximalScreen<Specification>{}, climb);
    expect(climbed_from.size() == 1 &&
               climbed_from[0] ==
                   std::vector<Specification>{held_strong, lost_strong},
           "accumulator: the climb starts from the stream's maximal set");
    const std::vector<Specification> repairs =
        specifications_of(output.repairs);
    expect(repairs.size() == 2 && holds(repairs, top) &&
               holds(repairs, lost_strong),
           "accumulator: the output is what the stream finishes on");
    expect(
        output.n_realizable == 5,
        "accumulator: n_realizable counts the stream's distinct pushes, got " +
            std::to_string(output.n_realizable));
}

// The climb is given the maximal gated repairs alone, deduplicated.
TEST(test_climb_receives_only_maximal_repairs) {
    const Specification spec_x = make_spec("x");
    const Specification spec_y = make_spec("y");
    const Specification spec_z = make_spec("z");
    FixedOrderScreen order;
    order.stronger_than = {{spec_x, spec_y}};
    std::vector<std::vector<Specification>> climbed_from;
    const RepairTransform<Specification> climb =
        [&climbed_from](const std::vector<Specification>& repairs) {
            climbed_from.push_back(repairs);
            return repairs;
        };
    std::vector<FilterRunStats> stats;
    const OutputSelection<Specification> selection =
        select_output<Specification>({spec_y, spec_x, spec_z, spec_x},
                                     order.screen(), climb, stats);
    expect(climbed_from.size() == 1, "accumulator: the climb runs once");
    expect(climbed_from[0] == std::vector<Specification>{spec_x, spec_z},
           "accumulator: the climb receives the maximal repairs alone, in "
           "order");
    expect(!order.calls.empty() &&
               order.calls[0] ==
                   std::vector<Specification>{spec_y, spec_x, spec_z},
           "accumulator: the screen sees the gated repairs deduplicated");
    expect(selection.repairs == std::vector<Specification>{spec_x, spec_z},
           "accumulator: a climb that moves nothing leaves the maximal set");
}

// Two climbs can reach one repair, and one can stop below another: the
// climbed results are deduplicated and screened again, and a member a climbed
// result implies drops out.
TEST(test_climbed_repairs_are_filtered_again) {
    const Specification spec_x = make_spec("x");
    const Specification spec_z = make_spec("z");
    const Specification top = make_spec("t");
    const Specification below = make_spec("b");
    FixedOrderScreen order;
    order.stronger_than = {{top, spec_x}, {top, spec_z}, {top, below}};
    const RepairTransform<Specification> climb =
        [&top, &below](const std::vector<Specification>& repairs) {
            std::vector<Specification> results;
            results.reserve(2 * repairs.size());
            for (std::size_t idx = 0; idx < repairs.size(); ++idx) {
                results.push_back(idx == 0 ? top : below);
                results.push_back(top);
            }
            return results;
        };
    std::vector<FilterRunStats> stats;
    const OutputSelection<Specification> selection =
        select_output<Specification>({spec_x, spec_z}, order.screen(), climb,
                                     stats);
    expect(selection.repairs == std::vector<Specification>{top},
           "accumulator: the climbed results reduce to their maximal member, "
           "got " +
               std::to_string(selection.repairs.size()) + " repair(s)");
    expect(order.calls.size() == 2 &&
               order.calls[1] ==
                   std::vector<Specification>{top, below, spec_x, spec_z},
           "accumulator: the second screen reads the distinct climbed "
           "results, then the members they came from");
    std::vector<std::string> rows;
    rows.reserve(stats.size());
    for (const FilterRunStats& row : stats) {
        rows.push_back(row.name);
    }
    expect(rows == std::vector<std::string>{"final/dedup", "final/implication",
                                            "final/climb", "final/climb/dedup",
                                            "final/climb/implication"},
           "accumulator: one filter-report row per final screen");

    // Without the screen there is nothing to prove a member weaker, so the
    // climbed results replace the members and are deduplicated.
    std::vector<FilterRunStats> plain_stats;
    const OutputSelection<Specification> plain = select_output<Specification>(
        {spec_x, spec_z}, MaximalScreen<Specification>{}, climb, plain_stats);
    expect(plain.repairs == std::vector<Specification>{top, below},
           "accumulator: without the screen the climbed results are "
           "deduplicated alone");
}

TEST(test_repeated_insertions_collapse) {
    RepairAccumulator<Specification> accumulator;
    // The same specification survives many generations, so the gate admits it
    // once per generation; the accumulator is a set, not a log.
    for (std::size_t gen = 0; gen < 5; ++gen) {
        accumulator.insert(make_spec("x"), gen + 1);
    }
    accumulator.insert(make_spec("y"), 5);
    expect(accumulator.specifications().size() == 2,
           "accumulator: repeated insertions of one specification collapse");
}

TEST(test_first_seen_order_is_kept) {
    RepairAccumulator<Specification> accumulator;
    accumulator.insert(make_spec("y"), 1);
    accumulator.insert(make_spec("x"), 2);
    accumulator.insert(make_spec("y"), 3);
    const std::vector<Specification>& kept = accumulator.specifications();
    expect(kept.size() == 2 && kept[0] == make_spec("y") &&
               kept[1] == make_spec("x"),
           "accumulator: order is first-seen, not the hash set's");
}

// A tombstoned guarantee is part of a specification's identity, so a candidate
// that deleted one must not collapse onto the candidate it was derived from.
TEST(test_a_removed_guarantee_is_a_distinct_repair) {
    Specification removed = make_spec("x");
    removed.m_guarantees[0].m_removed = true;
    RepairAccumulator<Specification> accumulator;
    accumulator.insert(make_spec("x"), 1);
    accumulator.insert(removed, 2);
    expect(accumulator.specifications().size() == 2,
           "accumulator: a deleted guarantee makes a distinct specification");
}

// A run that accumulates nothing leaves no directory behind, so a run that
// found no repair adds nothing to a campaign's output tree.
TEST(test_nothing_is_written_before_the_first_insert) {
    const TempDir dir("accumulator_tests");
    const RepairAccumulator<Specification> accumulator = json_accumulator(dir);
    expect(accumulator.specifications().empty() &&
               !std::filesystem::exists(accumulated_dir(dir)),
           "accumulator: nothing accumulated creates no accumulated directory");
}

// The point of writing as we go: a run killed mid-search keeps everything it
// had already accumulated, so each specification is a closed file before the
// next one is inserted.
TEST(test_one_file_per_accumulated_specification) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<Specification> accumulator = json_accumulator(dir);
    accumulator.insert(make_spec("x"), 1);
    expect(written_files(dir).size() == 1,
           "accumulator: the first insertion is on disk before the second");
    accumulator.insert(make_spec("y"), 3);
    // Already accumulated, so not a new repair and not a new file.
    accumulator.insert(make_spec("x"), 4);
    const std::vector<std::filesystem::path> paths = written_files(dir);
    expect(paths.size() == 2,
           "accumulator: one file per distinct accumulated specification");
    expect(
        paths[0].filename().string() == "gen01_0000.json" &&
            paths[1].filename().string() == "gen03_0001.json",
        "accumulator: file names carry the generation and a unique sequence");
}

TEST(test_written_files_parse_back_to_what_was_accumulated) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<Specification> accumulator = json_accumulator(dir);
    accumulator.insert(make_spec("x"), 1);
    accumulator.insert(make_spec("y"), 2);
    const std::vector<std::filesystem::path> paths = written_files(dir);
    expect(paths.size() == 2, "accumulator: both specifications were written");
    std::vector<Specification> parsed;
    parsed.reserve(paths.size());
    for (const std::filesystem::path& path : paths) {
        parsed.push_back(
            nlohmann::json::parse(read_text(path)).get<Specification>());
    }
    expect(holds(parsed, make_spec("x")) && holds(parsed, make_spec("y")),
           "accumulator: each file parses back to the specification written");
}

// The index is what makes a run's accumulation legible on a time axis: every
// "over time" metric reads it rather than the file names, which carry the
// generation but no clock.
TEST(test_the_index_carries_a_row_per_specification) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<Specification> accumulator = json_accumulator(dir);
    accumulator.insert(make_spec("x"), 1);
    accumulator.insert(make_spec("y"), 3);
    // Already accumulated, so neither a new file nor a new row.
    accumulator.insert(make_spec("x"), 4);

    const std::vector<std::string> rows = index_rows(dir);
    expect(rows.size() == 3,
           "accumulator: the index holds a header and one row per "
           "specification, found " +
               std::to_string(rows.size()));
    expect(rows[0] == "file\tgeneration\telapsed_s",
           "accumulator: the index leads with a header, once");
    expect(rows[1].rfind("gen01_0000.json\t1\t", 0) == 0,
           "accumulator: a row names its file and generation, got " + rows[1]);
    expect(rows[2].rfind("gen03_0001.json\t3\t", 0) == 0,
           "accumulator: rows follow accumulation order, got " + rows[2]);
}

// A run started again in an output directory that already holds an index
// replaces it. Appending doubled the rows of 15 re-run campaign directories,
// and every curve scored from them counted each repair twice.
TEST(test_a_fresh_run_replaces_an_existing_index) {
    const TempDir dir("accumulator_tests");
    {
        RepairAccumulator<Specification> earlier = json_accumulator(dir);
        earlier.insert(make_spec("x"), 1);
        earlier.insert(make_spec("y"), 2);
    }
    RepairAccumulator<Specification> later = json_accumulator(dir);
    later.insert(make_spec("y"), 1);

    const std::vector<std::string> rows = index_rows(dir);
    expect(rows.size() == 2,
           "accumulator: a second run leaves a header and its own row, found " +
               std::to_string(rows.size()) + " line(s)");
    expect(rows[0] == "file\tgeneration\telapsed_s",
           "accumulator: the replaced index leads with its header");
    expect(rows.size() < 2 || rows[1].rfind("gen01_0000.json\t1\t", 0) == 0,
           "accumulator: the replaced index holds the second run's row");
}

// A writer given no clock still writes its files; the column reads zero rather
// than the row being absent, so a reader never has to handle a ragged index.
TEST(test_the_index_reports_zero_without_a_clock) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<Specification> accumulator = json_accumulator(dir);
    accumulator.insert(make_spec("x"), 1);
    const std::vector<std::string> rows = index_rows(dir);
    expect(rows.size() == 2 && rows[1] == "gen01_0000.json\t1\t0.000000",
           "accumulator: a clockless writer stamps zero, got " +
               (rows.size() > 1 ? rows[1] : std::string("no row")));
}

// The clock reaches the index, and rows carry it in the order they were
// written. Whether the seconds are plausible is the driver's business; what
// this pins is that the writer asks the clock at all.
TEST(test_the_index_records_the_clock_it_was_given) {
    const TempDir dir("accumulator_tests");
    // One reading per row, in order.
    const std::vector<double> readings = {1.5, 4.25};
    std::size_t next = 0;
    RepairAccumulator<Specification> accumulator(
        AccumulatedRepairWriter(dir.string(), ".json",
                                [&] { return readings.at(next++); }),
        render_json);
    accumulator.insert(make_spec("x"), 1);
    accumulator.insert(make_spec("y"), 2);

    const std::vector<std::string> rows = index_rows(dir);
    expect(rows.size() == 3, "accumulator: two rows and a header");
    expect(rows[1] == "gen01_0000.json\t1\t1.500000",
           "accumulator: the first row carries its own elapsed time, got " +
               rows[1]);
    expect(rows[2] == "gen02_0001.json\t2\t4.250000",
           "accumulator: the second row carries its own, got " + rows[2]);
}

// The other path's serialiser, on the same writer. tlsf::write is the boundary
// where a specification becomes a document, so a tombstoned guarantee is absent
// from the file and the text parses back without it.
TEST(test_the_tlsf_serialiser_round_trips) {
    const TempDir dir("accumulator_tests");
    const tlsf::Specification spec = tlsf::parse(k_tlsf_spec);
    AccumulatedRepairWriter writer(dir.string(), ".tlsf");
    writer.write(2, tlsf::write(spec));
    const std::vector<std::filesystem::path> paths = written_files(dir);
    expect(
        paths.size() == 1 && paths[0].filename().string() == "gen02_0000.tlsf",
        "accumulator: the TLSF writer names its file the same way");
    expect(tlsf::parse(read_text(paths[0])) == spec,
           "accumulator: a TLSF file parses back to the specification written");
}

// The TLSF path's accumulator, as repair_modes builds it with its slot
// sidecar when @p with_slots is set.
RepairAccumulator<tlsf::Specification> tlsf_accumulator(const TempDir& dir,
                                                        bool with_slots) {
    RepairAccumulator<tlsf::Specification> accumulator(
        AccumulatedRepairWriter(dir.string(), ".tlsf"),
        [](const tlsf::Specification& spec) { return tlsf::write(spec); });
    if (with_slots) {
        accumulator.with_sidecar(".slots.tsv",
                                 [](const tlsf::Specification& spec) {
                                     return tlsf::write_slots(spec);
                                 });
    }
    return accumulator;
}

std::vector<std::string> file_names(const TempDir& dir) {
    std::vector<std::string> names;
    for (const std::filesystem::path& path : written_files(dir)) {
        names.push_back(path.filename().string());
    }
    return names;
}

// Each accumulated file gets its sidecar under the same stem, holding what the
// sidecar renderer makes of that file's specification, tombstones included.
// The index still lists only the specification files.
TEST(test_a_sidecar_is_written_beside_each_file) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<tlsf::Specification> accumulator =
        tlsf_accumulator(dir, true);
    const tlsf::Specification spec = tlsf::parse(k_tlsf_spec);
    tlsf::Specification removed = spec;
    removed.m_guarantee[0].m_removed = true;
    accumulator.insert(spec, 1);
    accumulator.insert(removed, 2);

    expect(
        file_names(dir) ==
            std::vector<std::string>{"gen01_0000.slots.tsv", "gen01_0000.tlsf",
                                     "gen02_0001.slots.tsv", "gen02_0001.tlsf"},
        "accumulator: a sidecar sits beside each file, named by its stem");
    expect(read_text(accumulated_dir(dir) / "gen01_0000.slots.tsv") ==
                   tlsf::write_slots(spec) &&
               read_text(accumulated_dir(dir) / "gen02_0001.slots.tsv") ==
                   tlsf::write_slots(removed),
           "accumulator: each sidecar renders its own file's specification");
    expect(index_rows(dir).size() == 3,
           "accumulator: sidecars add no rows to the index");
}

TEST(test_no_sidecar_is_written_unless_one_is_set) {
    const TempDir dir("accumulator_tests");
    RepairAccumulator<tlsf::Specification> accumulator =
        tlsf_accumulator(dir, false);
    accumulator.insert(tlsf::parse(k_tlsf_spec), 1);
    expect(file_names(dir) == std::vector<std::string>{"gen01_0000.tlsf"},
           "accumulator: without a sidecar only the specification is written");
}

// A sidecar that cannot be written costs the sidecars and nothing else: the
// specification files and the index carry on.
TEST(test_a_failed_sidecar_leaves_the_files_written) {
    const TempDir dir("accumulator_tests");
    // A directory where the first sidecar would go makes it unwritable.
    std::filesystem::create_directories(accumulated_dir(dir) /
                                        "gen01_0000.slots.tsv");
    RepairAccumulator<tlsf::Specification> accumulator =
        tlsf_accumulator(dir, true);
    const tlsf::Specification spec = tlsf::parse(k_tlsf_spec);
    tlsf::Specification removed = spec;
    removed.m_guarantee[0].m_removed = true;
    accumulator.insert(spec, 1);
    accumulator.insert(removed, 2);

    const std::filesystem::path dir_path = accumulated_dir(dir);
    expect(std::filesystem::exists(dir_path / "gen01_0000.tlsf") &&
               std::filesystem::exists(dir_path / "gen02_0001.tlsf"),
           "accumulator: a failed sidecar does not stop the specification "
           "files");
    expect(!std::filesystem::exists(dir_path / "gen02_0001.slots.tsv"),
           "accumulator: after one failure no further sidecar is tried");
    expect(index_rows(dir).size() == 3,
           "accumulator: a failed sidecar does not stop the index");
}

// The gate is handed the run's status objective so that, under MRS grading,
// it replays the walk scoring already memoised. Whatever that objective says
// is what the gate reads.
TEST(test_gate_reads_the_status_objective_it_is_given) {
    const tlsf::Specification spec = tlsf::parse(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN {\n"
        "  INPUTS { r0; }\n"
        "  OUTPUTS { g0; }\n"
        "  GUARANTEE { G (g0 <-> r0); }\n"
        "}\n");
    Config cfg;
    cfg.fitness.status_grading = StatusGrading::Mrs;
    expect(passes_output_gate(spec, cfg),
           "gate: a realizable specification passes on its own status call");
    const FitnessFunctionT<tlsf::Specification> below_top =
        [](const tlsf::Specification&) { return 0.5; };
    expect(!passes_output_gate(spec, cfg, below_top),
           "gate: a status objective below the top tier fails the gate");

    const AggregateWeightedFitnessFunctionT<tlsf::Specification> with_status(
        {{[](const tlsf::Specification&) { return 0.25; }, 1.0, "syntactic"},
         {[](const tlsf::Specification&) { return 1.0; }, 1.0, "status"}});
    const FitnessFunctionT<tlsf::Specification> found =
        status_objective_of(with_status);
    expect(found && found(spec) == 1.0,
           "gate: the objective named status is the one found");
    const AggregateWeightedFitnessFunctionT<tlsf::Specification> without(
        {{[](const tlsf::Specification&) { return 0.25; }, 1.0, "syntactic"}});
    expect(!status_objective_of(without),
           "gate: a run that weights no status hands the gate nothing");
}

}  // namespace
