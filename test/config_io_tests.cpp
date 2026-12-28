#include <cstddef>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config.hpp"
#include "config/keys.hpp"
#include "config_io.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "config_io";

Config config_capturing_warnings(const std::string& toml,
                                 std::string& warnings) {
    const std::ostringstream captured;
    std::streambuf* const previous = std::cerr.rdbuf(captured.rdbuf());
    try {
        Config cfg = config_from_toml_string(toml);
        std::cerr.rdbuf(previous);
        warnings = captured.str();
        return cfg;
    } catch (...) {
        std::cerr.rdbuf(previous);
        warnings = captured.str();
        throw;
    }
}

std::string warnings_from(const std::string& toml) {
    std::string warnings;
    config_capturing_warnings(toml, warnings);
    return warnings;
}

TEST(test_config_io_all_fields) {
    const std::string toml = R"(
[genetic]
generations     = 5
population_size = 100
crossover_rate  = 0.2
mutation_rate   = 0.8

[fitness]
weight_syntactic = 0.3
weight_semantic  = 0.4
weight_status    = 0.6
status_grading      = "mrs"
mrs_admission_order = "degree"

[mutation]
p_trigger  = 0.3
p_response = 0.7
p_timing   = 0.1

[model_counting]
default_bound = 10

[filters]
run_implication = false

[runtime]
black_timeout_ms = 500
parallel         = 4
)";
    const Config cfg = config_from_toml_string(toml);
    expect(cfg.genetic.generations == 5,
           "config_io: generations should be parsed from TOML");
    expect(cfg.genetic.population_size == 100,
           "config_io: population_size should be parsed from TOML");
    expect(cfg.genetic.crossover_rate == 0.2,
           "config_io: crossover_rate should be parsed from TOML");
    expect(cfg.genetic.mutation_rate == 0.8,
           "config_io: mutation_rate should be parsed from TOML");
    expect(cfg.fitness.weight_syntactic == 0.3,
           "config_io: fitness weight_syntactic should be parsed from TOML");
    expect(cfg.fitness.weight_semantic == 0.4,
           "config_io: fitness weight_semantic should be parsed from TOML");
    expect(cfg.fitness.weight_status == 0.6,
           "config_io: fitness weight_status should be parsed from TOML");
    expect(cfg.mutation.p_trigger == 0.3,
           "config_io: mutation p_trigger should be parsed from TOML");
    expect(cfg.mutation.p_response == 0.7,
           "config_io: mutation p_response should be parsed from TOML");
    expect(cfg.mutation.p_timing == 0.1,
           "config_io: mutation p_timing should be parsed from TOML");
    expect(cfg.model_counting.default_bound == 10,
           "config_io: model_counting.default_bound should be parsed");
    expect(!cfg.filters.run_implication,
           "config_io: filters run_implication should be false");
    expect(cfg.runtime.black_timeout == std::chrono::milliseconds{500},
           "config_io: runtime black_timeout_ms should be parsed from TOML");
    expect(cfg.runtime.parallel == 4,
           "config_io: runtime parallel should be parsed from TOML");
}

TEST(test_config_io_partial_overrides_defaults) {
    const std::string toml = R"(
[genetic]
generations = 5
)";
    const Config cfg = config_from_toml_string(toml);
    const Config defaults;
    expect(cfg.genetic.generations == 5,
           "config_io: partial TOML should override only specified fields");
    expect(cfg.genetic.population_size == defaults.genetic.population_size,
           "config_io: unspecified population_size should remain default");
    expect(cfg.genetic.crossover_rate == defaults.genetic.crossover_rate,
           "config_io: unspecified crossover_rate should remain default");
}

TEST(test_config_io_missing_file_throws) {
    expect_throws(
        [&] { config_from_toml("/tmp/peredur_test_nonexistent_config.toml"); },
        "config_io: missing file should throw", "does not exist");
}

TEST(test_config_io_invalid_toml_throws) {
    expect_throws(
        [&] { config_from_toml_string("this is not valid toml ==="); },
        "config_io: invalid TOML should throw");
}

TEST(test_config_io_out_of_range_probability_throws) {
    expect_throws(
        [&] { config_from_toml_string("[mutation]\np_trigger = 1.5\n"); },
        "config_io: out-of-range probability should throw", "p_trigger");
}

TEST(test_config_io_elitism_rate_parsed) {
    const Config cfg = config_from_toml_string(
        "[genetic]\nselection_rate = 0.6\nelitism_rate = 0.2\n");
    expect(cfg.genetic.elitism_rate == 0.2,
           "config_io: genetic.elitism_rate should be parsed from TOML");
}

TEST(test_config_io_elitism_not_less_than_selection_throws) {
    expect_throws(
        [&] {
            config_from_toml_string(
                "[genetic]\nselection_rate = 0.3\nelitism_rate = 0.3\n");
        },
        "config_io: elitism_rate not less than selection_rate should throw",
        "elitism_rate");
}

TEST(test_config_io_maximality_removal_parsed_with_demotion) {
    expect(!Config{}.genetic.maximality_removal,
           "config_io: maximality_removal should default to off");
    const Config cfg = config_from_toml_string(
        "[genetic]\nmaximality_demotion = true\nmaximality_removal = true\n");
    expect(cfg.genetic.maximality_demotion && cfg.genetic.maximality_removal,
           "config_io: maximality_removal should be parsed from TOML");
}

TEST(test_config_io_maximality_removal_without_demotion_throws) {
    expect_throws(
        [&] {
            config_from_toml_string("[genetic]\nmaximality_removal = true\n");
        },
        "config_io: maximality_removal without maximality_demotion should "
        "throw",
        "maximality_removal");
}

// The default asks for the server quietly, so that a build without one falls
// back to execs without a warning; only a config that sets the key warns.
TEST(test_config_io_spot_server_defaults_on_and_records_an_explicit_key) {
    expect(
        Config{}.runtime.spot_server && !Config{}.runtime.spot_server_explicit,
        "config_io: spot_server should default to on, unset by the user");
    const Config omitted = config_from_toml_string("[runtime]\nparallel = 2\n");
    expect(omitted.runtime.spot_server && !omitted.runtime.spot_server_explicit,
           "config_io: a config without spot_server keeps the quiet default");
    const Config explicit_on =
        config_from_toml_string("[runtime]\nspot_server = true\n");
    expect(explicit_on.runtime.spot_server &&
               explicit_on.runtime.spot_server_explicit,
           "config_io: spot_server = true should be recorded as explicit");
    const Config explicit_off =
        config_from_toml_string("[runtime]\nspot_server = false\n");
    expect(!explicit_off.runtime.spot_server &&
               explicit_off.runtime.spot_server_explicit,
           "config_io: spot_server = false should be parsed from TOML");
}

TEST(test_config_io_novelty_with_novelty_tiebreak_throws) {
    expect(!Config{}.genetic.novelty_tiebreak,
           "config_io: novelty_tiebreak should default to off");
    expect(config_from_toml_string("[genetic]\nnovelty_tiebreak = true\n")
               .genetic.novelty_tiebreak,
           "config_io: novelty_tiebreak should be parsed from TOML");
    expect_throws(
        [&] {
            config_from_toml_string(
                "[genetic]\nnovelty = true\nnovelty_tiebreak = true\n");
        },
        "config_io: novelty with novelty_tiebreak should throw",
        "novelty_tiebreak");
}

// An enum-valued key: its default, every spelling it accepts, and one it
// rejects. The default is read both from a bare Config and from a file that
// omits the key, since an archived config inherits it either way.
template <typename Enum>
struct EnumKey {
    std::string m_section;
    std::string m_key;
    ConfigField<Enum> m_member{};
    Enum m_default{};
    std::vector<std::pair<std::string, Enum>> m_spellings;
    std::string m_unknown;
    bool m_error_names_key = false;
};

template <typename Enum>
void expect_enum_key(const EnumKey<Enum>& key) {
    const std::string name = "config_io: " + key.m_section + "." + key.m_key;
    const auto toml = [&](const std::string& spelling) {
        return "[" + key.m_section + "]\n" + key.m_key + " = \"" + spelling +
               "\"\n";
    };
    expect(key.m_member.cref(Config{}) == key.m_default,
           name + " should default to the pinned value");
    expect(key.m_member.cref(config_from_toml_string("")) == key.m_default,
           name + " should keep its default when the file omits it");
    for (const auto& [spelling, value] : key.m_spellings) {
        std::string label = name;
        label.append(" = \"").append(spelling).append("\" should parse");
        expect(
            key.m_member.cref(config_from_toml_string(toml(spelling))) == value,
            label);
    }
    expect_throws([&] { config_from_toml_string(toml(key.m_unknown)); },
                  name + " = \"" + key.m_unknown + "\" should be rejected",
                  key.m_error_names_key ? key.m_key : std::string{});
}

TEST(test_config_io_enum_keys) {
    // Pinned because the default is what an archived config inherits wherever
    // it states no scheme. It has moved three times -- WeightedAverage, Nsga2
    // (renamed Nsga2Truncate, since removed), and Nsga2Apportion from
    // 2026-08-14 -- and only
    // the 64 `sweep_B_pop50_takeoff_*` configs under 2026-07-13-fretish-sweeps
    // are exposed.
    // See "Config vintage" in docs/dev/config-and-provenance.md before moving
    // it again.
    expect_enum_key<SelectionScheme>(
        {"genetic",
         "selection_scheme",
         config_field<&Config::genetic, &GeneticConfig::selection_scheme>(),
         SelectionScheme::Nsga2Apportion,
         {{"weighted", SelectionScheme::WeightedAverage},
          {"nsga2-apportion", SelectionScheme::Nsga2Apportion},
          {"random", SelectionScheme::Random}},
         "pareto",
         true});
    // Pinned because the default is what every archived config inherits: the
    // key did not exist before 2026-08-11, so no archived config can state it,
    // and its value before that date, "tiered", is now rejected. See "Config
    // vintage" in docs/dev/config-and-provenance.md.
    expect_enum_key<StatusGrading>(
        {"fitness",
         "status_grading",
         config_field<&Config::fitness, &FitnessConfig::status_grading>(),
         StatusGrading::Mrs,
         {{"mrs", StatusGrading::Mrs}, {"aurus", StatusGrading::Aurus}},
         "greedy",
         false});
    expect_enum_key<MrsAdmissionOrder>(
        {"fitness",
         "mrs_admission_order",
         config_field<&Config::fitness, &FitnessConfig::mrs_admission_order>(),
         MrsAdmissionOrder::Degree,
         {{"spec", MrsAdmissionOrder::Spec},
          {"degree", MrsAdmissionOrder::Degree}},
         "rotate",
         false});
    // Off, so that no archived config changes meaning by lacking the key.
    expect_enum_key<StatusTiebreak>(
        {"fitness",
         "status_tiebreak",
         config_field<&Config::fitness, &FitnessConfig::status_tiebreak>(),
         StatusTiebreak::None,
         {{"none", StatusTiebreak::None}, {"breach", StatusTiebreak::Breach}},
         "play",
         false});
    expect_enum_key<GateRealizable>(
        {"mutation",
         "gate_realizable",
         config_field<&Config::mutation, &MutationConfig::gate_realizable>(),
         GateRealizable::Exchange,
         {{"towards", GateRealizable::Towards},
          {"free", GateRealizable::Free},
          {"exchange", GateRealizable::Exchange}},
         "away",
         false});
    // Pinned at dfa, the engine every run used before the key existed.
    expect_enum_key<TraceCounter>(
        {"runtime",
         "trace_counter",
         config_field<&Config::runtime, &RuntimeConfig::trace_counter>(),
         TraceCounter::Dfa,
         {{"dfa", TraceCounter::Dfa},
          {"unrolled", TraceCounter::Unrolled},
          {"race", TraceCounter::Race},
          {"shape", TraceCounter::Shape}},
         "automaton",
         false});
}

// Re-added on 2026-11-19 after its retirement on 2026-11-18. At 1, its
// default, the climb runs once per repair in slot order, as it did while the
// key was retired.
TEST(test_config_io_climb_orders) {
    expect(config_from_toml_string("").filters.climb_orders == 1,
           "config_io: climb_orders should default to 1");
    expect(config_from_toml_string("[filters]\nclimb_orders = 4\n")
                   .filters.climb_orders == 4,
           "config_io: climb_orders should parse");
    expect_throws(
        [&] { config_from_toml_string("[filters]\nclimb_orders = 0\n"); },
        "config_io: climb_orders = 0 should throw");
}

// Pinned because every archived config omits these keys and inherits whatever
// they mean. Generations with no caps is what a run did before they existed, so
// the defaults have to keep reproducing it.
TEST(test_config_io_termination_defaults_to_generations) {
    const Config cfg = config_from_toml_string("");
    expect(cfg.genetic.termination == TerminationMode::Generations,
           "config_io: termination should default to Generations");
    expect(cfg.genetic.max_individuals == 0,
           "config_io: max_individuals should default to 0");
    expect(cfg.genetic.max_wall_s == 0,
           "config_io: max_wall_s should default to 0");
}

TEST(test_config_io_termination_individuals_parsed) {
    const Config cfg = config_from_toml_string(
        "[genetic]\ntermination = \"individuals\"\nmax_individuals = 1000\n");
    expect(cfg.genetic.termination == TerminationMode::Individuals,
           "config_io: termination = \"individuals\" should parse as "
           "Individuals");
    expect(cfg.genetic.max_individuals == 1000,
           "config_io: max_individuals should parse");
}

TEST(test_config_io_termination_rejects_unknown) {
    expect_throws(
        [&] { config_from_toml_string("[genetic]\ntermination = \"wall\"\n"); },
        "config_io: an unknown termination mode should throw");
}

// Rejected rather than read as unlimited: a run with no search budget is what
// the other mode is for, so a zero here is a typo rather than an intent.
TEST(test_config_io_individuals_without_a_cap_throws) {
    expect_throws(
        [&] {
            config_from_toml_string(
                "[genetic]\ntermination = \"individuals\"\n");
        },
        "config_io: termination = \"individuals\" with no cap should throw",
        "max_individuals");
}

TEST(test_config_io_negative_budgets_throw) {
    for (const char* toml : {"[genetic]\nmax_individuals = -1\n",
                             "[genetic]\nmax_wall_s = -1\n"}) {
        expect_throws([&] { config_from_toml_string(toml); },
                      "config_io: a negative budget should throw");
    }
}

TEST(test_config_io_max_wall_s_parsed_under_either_mode) {
    const Config generations =
        config_from_toml_string("[genetic]\nmax_wall_s = 7200\n");
    expect(generations.genetic.max_wall_s == 7200,
           "config_io: max_wall_s should parse under the Generations mode");
    const Config individuals = config_from_toml_string(
        "[genetic]\ntermination = \"individuals\"\nmax_individuals = 1000\n"
        "max_wall_s = 7200\n");
    expect(individuals.genetic.max_wall_s == 7200,
           "config_io: max_wall_s should parse under the Individuals mode");
}

// The two original spellings are rejected rather than aliased, and rejected by
// name: an archived config that sets one must fail loudly and say what to do,
// not run silently under a scheme this binary no longer calls by that name.
void expect_retired_spelling_rejected(const std::string& spelling) {
    const std::string msg = expect_throws(
        [&] {
            config_from_toml_string("[genetic]\nselection_scheme = \"" +
                                    spelling + "\"\n");
        },
        "config_io: the retired spelling " + spelling +
            " should be rejected, not aliased",
        spelling);
    expect(msg.find("PROVENANCE.json") != std::string::npos,
           "config_io: the error should say how to reproduce an archived "
           "campaign that sets " +
               spelling);
}

TEST(test_config_io_status_grading_tiered_rejected) {
    const std::string msg = expect_throws(
        [] {
            config_from_toml_string("[fitness]\nstatus_grading = \"tiered\"\n");
        },
        "config_io: the removed tiered grading should be rejected", "tiered");
    expect(msg.find("PROVENANCE.json") != std::string::npos &&
               msg.find("\"mrs\"") != std::string::npos,
           "config_io: the error should name the surviving gradings and say "
           "how to reproduce an archived campaign");
}

TEST(test_config_io_selection_scheme_retired_nsga2_rejected) {
    expect_retired_spelling_rejected("nsga2");
}

TEST(test_config_io_selection_scheme_retired_replicate_rejected) {
    expect_retired_spelling_rejected("nsga2-replicate");
}

TEST(test_config_io_selection_scheme_removed_truncate_rejected) {
    expect_retired_spelling_rejected("nsga2-truncate");
}

TEST(test_config_io_empty_string_gives_defaults) {
    const Config cfg = config_from_toml_string("");
    const Config defaults;
    expect(cfg.genetic.generations == defaults.genetic.generations,
           "config_io: empty TOML should give default generations");
    expect(cfg.genetic.population_size == defaults.genetic.population_size,
           "config_io: empty TOML should give default population_size");
}

// Every key k_config_keys declares, none of which may warn "unknown key". A
// key absent from this TOML is not covered, so a new key belongs here as well
// as in src/config/keys.hpp.
TEST(test_config_io_known_keys_do_not_warn) {
    const std::string toml = R"(
[genetic]
generations      = 5
population_size  = 100
selection_rate   = 0.5
elitism_rate     = 0.1
crossover_rate   = 0.2
mutation_rate    = 0.8
selection_scheme = "nsga2-apportion"

[fitness]
weight_syntactic = 0.3
weight_semantic  = 0.4
weight_status    = 0.6

[mutation]
p_trigger                = 0.3
p_response               = 0.7
p_timing                 = 0.1
p_add_assumption         = 0.05
p_conditional_assumption = 0.25
p_remove_guarantee       = 0.05
p_monotone               = 0.25

[tlsf.mutation]
p_assumption       = 0.3
p_temporal         = 0.2
p_clone_assumption = 0.25

[model_counting]
default_bound = 10

[filters]
run_implication = false

[runtime]
black_timeout_ms             = 500
ltlsynt_timeout_ms           = 30000
ltl2tgba_timeout_ms          = 1000
ltlfilt_timeout_ms           = 2000
parallel                     = 4
mrs_speculation_depth        = 1
max_scoring_failure_rate     = 0.05
)";
    const std::string warnings = warnings_from(toml);
    expect(warnings.empty(),
           "config_io: a config of known keys should warn about none, got: " +
               warnings);
}

// A removed key is warned about with a hint saying why it is gone, rather than
// as a bare typo: an archived config's omitted keys take the binary's current
// default, so a removed key is the one case the config cannot be reinterpreted.
TEST(test_config_io_retired_key_warns_with_hint) {
    const std::string warnings =
        warnings_from("[mutation]\nstrengthen_assumptions = false\n");
    expect(warnings.find("unknown key mutation.strengthen_assumptions") !=
               std::string::npos,
           "config_io: a removed key should be named by its full path");
    expect(warnings.find("removed:") != std::string::npos,
           "config_io: a removed key's warning should say why it is gone, "
           "got: " +
               warnings);
}

// The keys removed with their operators or gates take the same path: each is
// warned about by its full path with a removal hint, and ignored rather than
// rejected, so an archived config that sets one still loads.
TEST(test_config_io_removed_operator_keys_warn_and_are_ignored) {
    const std::vector<std::pair<std::string, std::string>> removed = {
        {"filters", "run_vacuity = false"},
        {"mutation", "allow_output_assumptions = false"},
        {"tlsf.mutation", "p_remove_assumption = 0.5"},
        {"tlsf.mutation", "p_burst_continue = 0.5"},
        {"runtime", "ganak_timeout_ms = 4000"},
        {"runtime", "max_concurrent_realizability = 6"},
        {"tlsf.mutation", "max_assumption_width = 3"},
        {"tlsf.mutation", "p_bare_assumption = 0.25"},
        {"tlsf", "repair_mode = \"muc\""},
        {"fitness", "keyword_similarity = \"semantic\""},
        {"genetic", "accumulate_repairs = false"},
        {"model_counting", "metric = \"direct\""},
        {"fitness", "semantic_trace_weight = 0.5"},
        {"tlsf", "muc_max_iterations = 32"},
        {"runtime", "dashboard = true"},
        {"mutation", "p_sideways = 0.5"},
        {"filters", "climb_order = \"similarity\""},
    };
    for (const auto& [section, line] : removed) {
        const std::string key = line.substr(0, line.find(' '));
        std::string path = section;
        path += '.';
        path += key;
        std::string toml = "[";
        toml += section;
        toml += "]\n";
        toml += line;
        toml += '\n';
        const std::string warnings = warnings_from(toml);
        std::string prefix = "config_io: removed key ";
        prefix += path;
        expect(warnings.find("unknown key " + path) != std::string::npos,
               prefix + " should be named by its full path");
        std::string hint_message = prefix;
        hint_message += " should carry a removal hint, got: ";
        hint_message += warnings;
        expect(warnings.find("(removed") != std::string::npos, hint_message);
    }
}

// The full warning for every removed key, pinned word for word: campaign
// scripts and readers match on these lines, so moving the hints into a table
// must not change one.
TEST(test_config_io_retired_key_hints_are_pinned) {
    const std::vector<std::pair<std::string, std::string>> expected = {
        {"fitness.weight_halstead",
         "removed: the Halstead objective no longer exists"},
        {"mutation.strengthen_assumptions",
         "removed: assumptions are always mutated in the strengthening "
         "direction"},
        {"tlsf.mutation.p_union_assumption",
         "removed: the union crossover no longer exists"},
        {"tlsf.mutation.p_monotone",
         "removed: set [mutation] p_monotone, which both paths read"},
        {"tlsf.mutation.connective_implies",
         "removed: the case (2d) graft always offers ->"},
        {"tlsf.mutation.monotone_atom_rules",
         "removed: the monotone rewrite always offers every rule"},
        {"tlsf.mutation.monotone_extra_rules",
         "removed: the monotone rewrite always offers every rule"},
        {"filters.run_weakening",
         "removed: the final weakening screen no longer exists"},
        {"filters.run_well_separation",
         "removed: the status score and the output gate enforce "
         "well-separation"},
        {"filters.run_vacuity",
         "removed: vacuity now always runs per generation"},
        {"mutation.allow_output_assumptions",
         "removed: output assumptions are always allowed"},
        {"tlsf.mutation.p_remove_assumption", "removed with its operator"},
        {"tlsf.mutation.p_burst_continue", "removed with its operator"},
        {"runtime.ganak_timeout_ms", "removed: ganak runs without a timeout"},
        {"tlsf.mutation.max_assumption_width",
         "removed: an appended assumption's body is one literal"},
        {"tlsf.mutation.p_bare_assumption",
         "removed: an appended fairness assumption is always G F"},
        {"model_counting.metric",
         "removed: trace counts always combine on the logarithmic metric"},
        {"genetic.accumulate_repairs",
         "removed: every run accumulates gate-passing repairs"},
        {"fitness.keyword_similarity",
         "removed: the keyword orders always join the semantic objective, at "
         "weight 1/2"},
        {"fitness.semantic_trace_weight",
         "removed: the keyword orders always join the semantic objective, at "
         "weight 1/2"},
        {"tlsf.repair_mode",
         "removed: TLSF repair always evolves the whole specification; the "
         "mucs tool still extracts cores"},
        {"tlsf.muc_max_iterations",
         "removed: TLSF repair always evolves the whole specification; the "
         "mucs tool still extracts cores"},
        {"runtime.max_concurrent_realizability",
         "removed: no concurrency cap; bound RAM with runtime.parallel"},
        {"runtime.dashboard", "removed: the live dashboard no longer exists"},
        {"mutation.p_sideways",
         "removed: under direction_gated an incomparable free rewrite is "
         "always kept"},
        {"filters.climb_order",
         "removed: the first climb tries its steps in slot order; "
         "filters.climb_orders adds pseudo-random orders"},
    };
    for (const auto& [path, hint] : expected) {
        const std::size_t dot = path.rfind('.');
        std::string toml = "[";
        toml += path.substr(0, dot);
        toml += "]\n";
        toml += path.substr(dot + 1);
        toml += " = 1\n";
        std::string line = "config: unknown key ";
        line += path;
        line += " (";
        line += hint;
        line += "), ignoring\n";
        const std::string warnings = warnings_from(toml);
        std::string message = "config_io: the warning for ";
        message += path;
        message += " should read exactly: ";
        message += line;
        message += "got: ";
        message += warnings;
        expect(warnings == line, message);
    }
}

TEST(test_config_io_unknown_section_warns) {
    const std::string warnings = warnings_from("[genetics]\ngenerations = 5\n");
    expect(warnings.find("unknown section [genetics]") != std::string::npos,
           "config_io: an unknown section should be named in a warning");
}

TEST(test_config_io_unknown_key_warns) {
    const std::string warnings = warnings_from("[genetic]\ngenerationss = 5\n");
    expect(
        warnings.find("unknown key genetic.generationss") != std::string::npos,
        "config_io: an unknown key should be warned about by its full path");
}

TEST(test_config_io_unknown_top_level_key_warns) {
    const std::string warnings = warnings_from("generations = 5\n");
    expect(warnings.find("unknown key generations") != std::string::npos,
           "config_io: a key outside any section should be warned about");
}

TEST(test_config_io_unknown_nested_key_warns) {
    const std::string warnings = warnings_from(
        "[tlsf.mutation]\np_assumption_ = 0.3\np_temporal_ = 0.2\n");
    expect(warnings.find("unknown key tlsf.mutation.p_assumption_") !=
               std::string::npos,
           "config_io: an unknown key in a nested section should be warned "
           "about by its full path");
    expect(warnings.find("unknown key tlsf.mutation.p_temporal_") !=
               std::string::npos,
           "config_io: a second unknown key in [tlsf.mutation] should also be "
           "warned about by its full path");
}

TEST(test_config_io_unknown_nested_section_warns) {
    const std::string warnings =
        warnings_from("[filters.interval]\ndedup = 2\n");
    expect(warnings.find("unknown section [filters.interval]") !=
               std::string::npos,
           "config_io: an unknown nested section should be warned about by its "
           "full path");
}

// A key in the wrong section is the typo the per-section spec exists to catch.
TEST(test_config_io_misplaced_key_warns) {
    const std::string warnings = warnings_from("[fitness]\ngenerations = 5\n");
    expect(
        warnings.find("unknown key fitness.generations") != std::string::npos,
        "config_io: a known key in the wrong section should be warned "
        "about");
}

TEST(test_config_io_unknown_key_still_applies_known_ones) {
    std::string warnings;
    const Config cfg = config_capturing_warnings(
        "[genetic]\ngenerations = 5\nnonsense = 1\n", warnings);
    expect(cfg.genetic.generations == 5,
           "config_io: an unknown key should not stop known keys applying");
}

}  // namespace
