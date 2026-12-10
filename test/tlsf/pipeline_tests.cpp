#include <cstddef>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "genetic/random_source.hpp"
#include "runner/black.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/pipeline.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_pipeline";

// The same arbiter with the missing fairness assumptions restored.
const char* const k_realizable =
    "INFO { SEMANTICS: Mealy; }\n"
    "MAIN {\n"
    "  INPUTS { r0; r1; }\n"
    "  OUTPUTS { g0; g1; }\n"
    "  ASSUME { G F r0; G F r1; }\n"
    "  GUARANTEE {\n"
    "    G (g0 -> r0);\n"
    "    G (g1 -> r1);\n"
    "    G !(g0 & g1);\n"
    "    G F g0;\n"
    "    G F g1;\n"
    "  }\n"
    "}\n";

TEST(test_arbiter_realizability) {
    const tlsf::Specification unrealizable =
        tlsf::parse(k_unrealizable_arbiter);
    const tlsf::Specification realizable = tlsf::parse(k_realizable);
    expect(!is_realizable(unrealizable),
           "arbiter: spec without fairness is unrealizable");
    expect(is_realizable(realizable),
           "arbiter: spec with fairness assumptions is realizable");
}

TEST(test_run_repair_end_to_end) {
    const TempDir temp_dir("tlsf_pipeline_test");
    const std::filesystem::path& dir = temp_dir.path();
    const std::filesystem::path input_path =
        write_text(dir / "spec.tlsf", k_unrealizable_arbiter);

    Config cfg;
    cfg.genetic.generations = 2;
    cfg.genetic.population_size = 20;
    cfg.runtime.parallel = 1;
    cfg.model_counting.default_bound = 3;

    const RandomSource random_source = make_random_source_from_seed(1234);
    SearchBudget budget(cfg.genetic, SearchBudget::Clock::now());
    expect(tlsf::run_repair(input_path.string(), dir.string(), cfg,
                            random_source, budget)
               .has_value(),
           "pipeline: run_repair succeeds");

    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".tlsf" ||
            entry.path().filename() == "spec.tlsf") {
            continue;
        }
        const std::ifstream repair(entry.path());
        std::ostringstream contents;
        contents << repair.rdbuf();
        const tlsf::Specification spec = tlsf::parse(contents.str());
        expect(is_realizable(spec),
               "pipeline: each written repair re-parses and is realizable");

        // Each repair carries a sidecar fitness record with the weighted total
        // and the per-objective breakdown, mirroring the FRETISH output.
        const std::filesystem::path fitness_path =
            entry.path().parent_path() /
            (entry.path().stem().string() + ".fitness.json");
        expect(std::filesystem::exists(fitness_path),
               "pipeline: each repair has a .fitness.json sidecar");
        const std::ifstream fitness_stream(fitness_path);
        std::ostringstream fitness_contents;
        fitness_contents << fitness_stream.rdbuf();
        const nlohmann::json record =
            nlohmann::json::parse(fitness_contents.str());
        expect(record.contains("total") && record.at("total").is_number(),
               "pipeline: fitness record has a numeric total");
        expect(record.contains("components") &&
                   record.at("components").is_array() &&
                   !record.at("components").empty(),
               "pipeline: fitness record lists per-objective components");
        for (const nlohmann::json& component : record.at("components")) {
            expect(component.contains("name") &&
                       component.at("name").is_string() &&
                       component.contains("score") &&
                       component.at("score").is_number() &&
                       component.contains("weight") &&
                       component.at("weight").is_number(),
                   "pipeline: each component has name, score, and weight");
        }
    }
}

}  // namespace
