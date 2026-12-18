#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/syscall.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "read_until_eof.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/tool_paths.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

// Where the driver binaries land, from CMake. These suites are the only place
// the test binary reaches for another target's output, so the path arrives as
// a definition rather than being reconstructed from argv[0].
#ifndef PEREDUR_DRIVER_DIR
#error "PEREDUR_DRIVER_DIR must be defined by the build"
#endif

namespace {

using std::chrono::milliseconds;

// A driver that has not answered by now is wedged rather than slow: the
// specifications below decide in tens of milliseconds, and the longest run any
// suite here asks for is two generations over a population of eight.
constexpr milliseconds k_deadline{120'000};

// One request signal, one grant signal, and no way to serve a request every
// tick while alternating: the environment holds `req` high and the second
// guarantee forbids two grants in a row. Small enough that ltlsynt decides it
// in milliseconds, which is what makes it usable in eight suites.
const char* const k_unrealizable = R"(INFO {
  TITLE:       "alternating grant"
  DESCRIPTION: "unrealizable: a persistent request outruns the alternation"
  SEMANTICS:   Mealy
  TARGET:      Mealy
}

MAIN {
  INPUTS { req; }
  OUTPUTS { grant; }
  GUARANTEES {
    G(req -> X grant);
    G(grant -> X !grant);
  }
}
)";

// The same specification with the assumption that closes the gap, which is
// what `p_add_assumption` reaches for. Realizable, a genuine weakening of the
// above, and well separated, so `lint-ideals` passes it on every check.
const char* const k_realizable = R"(INFO {
  TITLE:       "alternating grant"
  DESCRIPTION: "realizable: the request cannot persist"
  SEMANTICS:   Mealy
  TARGET:      Mealy
}

MAIN {
  INPUTS { req; }
  OUTPUTS { grant; }
  ASSUMPTIONS {
    G(req -> X !req);
  }

  GUARANTEES {
    G(req -> X grant);
    G(grant -> X !grant);
  }
}
)";

// The FRETISH half, so that `peredur` is exercised on both front ends: the
// TLSF specification above never reaches src/repair/, and the two paths share
// only the CLI.
const char* const k_fretish = R"({
  "assumptions": [],
  "guarantees": [
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "takeoff_roll",
      "timing": { "type": "ForTicks", "ticks": 5 }
    },
    {
      "condition": "!takeoff_roll",
      "condition-type": "trigger",
      "response": "lift_off",
      "timing": { "type": "AfterTicks", "ticks": 1 }
    }
  ],
  "in_atoms": [],
  "out_atoms": ["takeoff_roll", "lift_off"]
}
)";

// The same specification with its second guarantee dropped, which the FRETISH
// implication check reads as a weakening: the full spec's lowering is the
// conjunction of both guarantees and implies this one, and the reverse fails
// on the guarantee that is gone. The atom lists are untouched so the two share
// an alphabet.
const char* const k_fretish_weaker = R"({
  "assumptions": [],
  "guarantees": [
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "takeoff_roll",
      "timing": { "type": "ForTicks", "ticks": 5 }
    }
  ],
  "in_atoms": [],
  "out_atoms": ["takeoff_roll", "lift_off"]
}
)";

// Two generations over eight individuals, single-threaded. The width is the
// smallest that reliably leaves the filters something to report; the thread
// count is pinned because a run these suites compare against itself must not
// depend on how many cores the machine has.
// Two generations of eight on one thread, plus a non-default value for one key
// that only the *other* path reads, so the extra key changes nothing about the
// search and the warning and the manifest's null are all it can affect.
const char* const k_config_with_fretish_key = R"([genetic]
generations = 2
population_size = 8

[mutation]
p_trigger = 0.9

[runtime]
parallel = 1
)";

const char* const k_config_with_tlsf_key = R"([genetic]
generations = 2
population_size = 8

[tlsf.mutation]
p_temporal = 0.4

[runtime]
parallel = 1
)";

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

struct DriverRun {
    int m_exit_code = -1;
    /// stdout and stderr merged, as execute_and_capture returns them.
    std::string m_output;
};

DriverRun run_driver(const std::string& name,
                     const std::vector<std::string>& arguments) {
    std::vector<std::string> argv{std::string(PEREDUR_DRIVER_DIR) + "/" + name};
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    const ProcessResult result = execute_and_capture(argv, k_deadline);
    expect(!result.m_timed_out, name + ": answered within its deadline");
    return {result.m_exit_code, result.m_output};
}

// Every driver answers --version with the commit it was built from, and
// nothing but src/version.cpp reads the generated header, so this is the only
// place a binary built against a stale one would show up.
void expect_reports_version(const std::string& name) {
    const DriverRun run = run_driver(name, {"--version"});
    expect(run.m_exit_code == 0, name + ": --version exits zero");
    expect(contains(run.m_output, "commit="),
           name + ": --version names its commit");
    expect(contains(run.m_output, "commit_short="),
           name + ": --version abbreviates its commit");
    expect(contains(run.m_output, "dirty="),
           name + ": --version reports the tree state");
}

// The repairs themselves, which a TLSF run writes beside a `repair_N.fitness`
// sidecar of the same stem prefix: matching on the prefix alone counts each
// repair twice.
std::vector<std::filesystem::path> repair_files(
    const std::filesystem::path& dir) {
    const std::string prefix = "repair_";
    std::vector<std::filesystem::path> found;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::string stem = entry.path().stem().string();
        if (stem.rfind(prefix, 0) != 0) {
            continue;
        }
        const std::string index = stem.substr(prefix.size());
        const bool is_repair =
            !index.empty() &&
            std::all_of(index.begin(), index.end(), [](unsigned char digit) {
                return std::isdigit(digit);
            });
        if (is_repair) {
            found.push_back(entry.path());
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

// The contract every completed run has to satisfy, whatever the search found.
// Deliberately not "N repairs": which candidates survive is a property of the
// operators, pinned by the determinism suite, and asserting it here would make
// every deliberate change to the search break the driver's own test.
nlohmann::json expect_run_manifest(const std::filesystem::path& dir,
                                   const std::string& input, int seed,
                                   const std::string& label) {
    const std::filesystem::path manifest_path = dir / "run.json";
    expect(std::filesystem::exists(manifest_path), label + ": writes run.json");
    const nlohmann::json manifest =
        nlohmann::json::parse(read_text(manifest_path));
    expect(manifest.at("seed").get<int>() == seed,
           label + ": the manifest carries the seed it was given");
    expect(manifest.at("input").get<std::string>() == input,
           label + ": the manifest names its input");
    expect(manifest.contains("schema_version"),
           label + ": the manifest is versioned");
    // Which solvers gave the verdicts. The test tree builds all three, so each
    // has to answer its version probe.
    for (const char* name : {"spot", "ganak", "black"}) {
        const nlohmann::json& tool = manifest.at("external_tools").at(name);
        const std::string where = label + ": external_tools." + name;
        expect(tool.at("path").is_string() &&
                   !tool.at("path").get<std::string>().empty(),
               where + " records its resolved path");
        expect(tool.at("from_env").is_boolean(),
               where + " records whether the environment supplied it");
        expect(tool.at("version").is_string() &&
                   !tool.at("version").get<std::string>().empty(),
               where + " records its version");
        expect(tool.at("version_error").is_null(),
               where + " records no version error");
    }
    expect(
        manifest.at("config").at("genetic").at("generations").get<int>() == 2,
        label + ": the manifest echoes the config it ran under");
    expect(manifest.at("config").at("runtime").at("parallel").get<int>() == 1,
           label + ": the manifest echoes the thread count it ran under");
    expect(
        manifest.at("n_repairs").get<std::size_t>() == repair_files(dir).size(),
        label + ": the manifest's repair count matches the files written");
    // Every memo in the run, since a hit rate is what a campaign reads and
    // three of these reached no field at all before schema 20. Checked by name
    // rather than by count: a cache dropped from the block is the failure this
    // is here for, and it is silent everywhere else.
    const nlohmann::json& caches = manifest.at("caches");
    for (const char* name :
         {"fitness", "satisfiability", "realizability", "count_traces",
          "ltl2tgba", "ganak", "remove_wm", "spot_satisfiable"}) {
        expect(caches.contains(name),
               label + ": the manifest reports the " + name + " cache");
        expect(caches.at(name).contains("hits") &&
                   caches.at(name).contains("misses"),
               label + ": the " + std::string(name) +
                   " cache reports both hits and misses");
    }
    // The pairwise sweep's counters, on the same argument as the caches above:
    // they reached no field at all before schema 23, so a field silently
    // dropped from this block fails nowhere else.
    const nlohmann::json& implication = manifest.at("implication");
    for (const char* name : {"comparisons", "skipped", "duplicates", "timeouts",
                             "equivalent_collapsed"}) {
        expect(
            implication.contains(name),
            label + ": the manifest reports implication." + std::string(name));
    }
    // A repair written with the filter on came out of the stream, which
    // merged at least one batch; with the filter off there is no stream.
    const double stream_cpu_s = implication.at("stream_cpu_s").get<double>();
    if (!manifest.at("config")
             .at("filters")
             .at("run_implication")
             .get<bool>()) {
        expect(stream_cpu_s == 0.0,
               label + ": a run with no stream charges it no CPU time");
    } else if (manifest.at("n_repairs").get<std::size_t>() > 0) {
        expect(stream_cpu_s > 0.0,
               label + ": a run whose stream merged charges it CPU time");
    }
    const nlohmann::json& climb = manifest.at("climb");
    for (const char* name :
         {"climbed", "steps_tried", "steps_accepted", "queries",
          "ltlsynt_execs", "memo_hits", "subsumed", "rule_subsumed",
          "satisfiability_routed", "controller_hits"}) {
        expect(climb.contains(name),
               label + ": the manifest reports climb." + std::string(name));
    }
    const nlohmann::json& execs = caches.at("realizability").at("execs");
    for (const char* name :
         {"realizable", "unrealizable", "timed_out", "capability_errors",
          "speculative", "decompose_reasks", "reasks_decided",
          "decided_over_1s", "decided_over_2s", "decided_over_5s",
          "slowest_decided_s"}) {
        expect(execs.contains(name), label +
                                         ": the manifest reports "
                                         "caches.realizability.execs." +
                                         std::string(name));
    }
    const nlohmann::json& speculation = manifest.at("mrs_speculation");
    for (const char* name : {"issued", "started", "consumed", "killed"}) {
        expect(speculation.contains(name),
               label + ": the manifest reports mrs_speculation." +
                   std::string(name));
    }
    // ltlfilt's exec count is over both of its counted entry points, which is
    // the set its total_s is over; reporting one of them divided a tool's
    // seconds by a fraction of its calls.
    expect(
        manifest.at("tool_calls")
                .at("ltlfilt")
                .at("calls")
                .get<std::size_t>() ==
            caches.at("remove_wm").at("misses").get<std::size_t>() +
                caches.at("spot_satisfiable").at("misses").get<std::size_t>(),
        label + ": ltlfilt's call count covers both entry points");
    // Every counted call and memo answer is attributed to exactly one
    // mechanism, so the split sums back to the per-tool totals.
    const nlohmann::json& by_mechanism = manifest.at("solver_calls");
    for (const auto& [tool, row] : manifest.at("tool_calls").items()) {
        std::string where = label;
        where.append(": ").append(tool);
        std::size_t calls = 0;
        std::size_t cache_hits = 0;
        double cpu_s = 0.0;
        for (const auto& [mechanism, tools] : by_mechanism.items()) {
            const nlohmann::json& cell = tools.at(tool);
            calls += cell.at("calls").get<std::size_t>();
            cache_hits += cell.at("cache_hits").get<std::size_t>();
            cpu_s += cell.at("cpu_s").get<double>();
            // Every exec forks a process, which costs some CPU.
            std::string message = where;
            message.append("'s CPU is positive under ").append(mechanism);
            expect(cell.at("calls").get<std::size_t>() == 0 ||
                       cell.at("cpu_s").get<double>() > 0.0,
                   message);
        }
        expect(calls == row.at("calls").get<std::size_t>(),
               where + "'s calls sum over the mechanisms");
        expect(cache_hits == row.value("cache_hits", std::size_t{0}),
               where + "'s cache hits sum over the mechanisms");
        // The cells hold whole nanoseconds, the row a double.
        const double tolerance =
            1e-6 + (1e-9 * static_cast<double>(row.at("calls").get<int>()));
        expect(std::abs(cpu_s - row.at("cpu_s").get<double>()) <= tolerance,
               where + "'s CPU sums over the mechanisms");
    }
    // Scoring asks the status objective's solvers on every front end.
    const nlohmann::json& status = by_mechanism.at("scoring_status");
    std::size_t status_activity = 0;
    for (const auto& [tool, counts] : status.items()) {
        status_activity += counts.at("calls").get<std::size_t>() +
                           counts.at("cache_hits").get<std::size_t>();
    }
    expect(status_activity > 0,
           label + ": status scoring's solver calls are attributed to it");
    return manifest;
}

TEST_IN("driver_peredur", test_peredur_repairs_tlsf) {
    const TempDir dir("e2e_peredur_tlsf");
    const std::string input =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_with_fretish_key)
            .string();
    const std::filesystem::path first = dir.path() / "first";
    const std::filesystem::path second = dir.path() / "second";
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", first.string(),
                    "--config", config, "--seed", "2", "--repair-summary"});
    expect(run.m_exit_code == 0, "peredur: a TLSF run exits zero");
    expect(contains(run.m_output, "Seed: 2"),
           "peredur: the run prints the seed it was given");
    expect(!contains(run.m_output, "Filter report:"),
           "peredur: the filter report stays off stdout by default");
    expect(contains(run.m_output, "Done in"),
           "peredur: the run prints its closing line");
    const nlohmann::json manifest =
        expect_run_manifest(first, input, 2, "peredur/tlsf");
    // A key only the FRETISH path reads is warned about when it is changed,
    // and recorded as null, since this run's search never read it.
    expect(contains(run.m_output,
                    "config key mutation.p_trigger is read only "
                    "on the FRETISH path"),
           "peredur: a TLSF run warns about a changed FRETISH-only key");
    expect(!contains(run.m_output, "config key mutation.p_response"),
           "peredur: a FRETISH-only key left at its default is not warned "
           "about");
    const nlohmann::json& config_block = manifest.at("config");
    expect(config_block.at("mutation").at("p_trigger").is_null() &&
               config_block.at("mutation").at("p_stop").is_null(),
           "peredur: a TLSF manifest records FRETISH-only keys as null");
    expect(config_block.at("tlsf").at("mutation").at("p_temporal").is_number(),
           "peredur: a TLSF manifest records the TLSF keys");
    // Counted with maximality_demotion off, as on FRETISH and PSP.
    const nlohmann::json& front = manifest.at("final_front");
    expect(front.is_object() && front.at("members").is_number() &&
               front.at("realizable").is_number() &&
               front.at("gutted").is_number(),
           "peredur: a TLSF manifest counts the final front without "
           "maximality_demotion");

    // The same seed twice, which is the whole claim --seed makes. Compared over
    // the repairs rather than run.json, whose timings are wall-clock.
    const DriverRun again = run_driver(
        "peredur", {"--input", input, "--output-dir", second.string(),
                    "--config", config, "--seed", "2", "--diagnostics"});
    expect(again.m_exit_code == 0, "peredur: the repeat run exits zero");
    expect(contains(again.m_output, "Filter report:"),
           "peredur: --diagnostics prints the filter report");
    expect(!contains(again.m_output, "\nrepair_0.tlsf\n"),
           "peredur: a run lists no repair unless asked");
    const std::vector<std::filesystem::path> first_repairs =
        repair_files(first);
    const std::vector<std::filesystem::path> second_repairs =
        repair_files(second);
    expect(first_repairs.size() == second_repairs.size(),
           "peredur: one seed writes the same number of repairs twice");
    expect(
        first_repairs.empty() || contains(run.m_output, "\nrepair_0.tlsf\n  "),
        "peredur: --repair-summary lists what the first repair changed");
    for (std::size_t i = 0; i < first_repairs.size(); ++i) {
        expect(first_repairs[i].filename() == second_repairs[i].filename(),
               "peredur: the repairs are named the same way twice");
        expect(read_text(first_repairs[i]) == read_text(second_repairs[i]),
               "peredur: one seed writes byte-identical repairs twice");
    }
}

// examples/psp-arbiter: two bounded responses that conflict under one
// assumption.
const char* const k_psp_arbiter = R"json({
  "assumptions": [
    {
      "pattern": "universality",
      "scope": "globally",
      "s": "!(start & stop)"
    }
  ],
  "guarantees": [
    {
      "pattern": "bounded-response",
      "count": 1,
      "scope": "afteruntil",
      "p": "req",
      "s": "grant",
      "q": "start",
      "r": "stop"
    },
    {
      "pattern": "bounded-response",
      "count": 1,
      "scope": "afteruntil",
      "p": "req",
      "s": "!grant",
      "q": "start",
      "r": "stop"
    }
  ],
  "in_atoms": ["req", "start", "stop"],
  "out_atoms": ["grant"]
}
)json";

TEST_IN("driver_peredur", test_peredur_repairs_psp) {
    const TempDir dir("e2e_peredur_psp");
    const std::string input =
        write_text(dir.path() / "spec.psp", k_psp_arbiter).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_with_tlsf_key).string();
    const std::filesystem::path first = dir.path() / "first";
    const std::filesystem::path second = dir.path() / "second";
    std::filesystem::create_directories(first);
    std::filesystem::create_directories(second);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", first.string(),
                    "--config", config, "--seed", "3", "--repair-summary"});
    expect(run.m_exit_code == 0, "peredur: a PSP run exits zero");
    expect(contains(run.m_output, "Done in"),
           "peredur: the PSP run prints its closing line");
    const nlohmann::json manifest =
        expect_run_manifest(first, input, 3, "peredur/psp");
    expect(contains(run.m_output,
                    "config key tlsf.mutation.p_temporal is read "
                    "only on the TLSF path; this PSP run ignores it"),
           "peredur: a PSP run warns about a changed TLSF-only key");
    const nlohmann::json& config_block = manifest.at("config");
    expect(config_block.at("mutation").at("p_trigger").is_null(),
           "peredur: a PSP manifest records FRETISH-only keys as null");
    expect(config_block.at("psp").at("p_pattern").is_number() &&
               config_block.at("genetic").at("novelty").is_boolean(),
           "peredur: a PSP manifest records the PSP and ordered keys");

    const DriverRun again = run_driver(
        "peredur", {"--input", input, "--output-dir", second.string(),
                    "--config", config, "--seed", "3"});
    expect(again.m_exit_code == 0, "peredur: the repeat PSP run exits zero");
    const std::vector<std::filesystem::path> first_repairs =
        repair_files(first);
    const std::vector<std::filesystem::path> second_repairs =
        repair_files(second);
    expect(first_repairs.size() == second_repairs.size(),
           "peredur: one seed writes the same PSP repairs twice");
    for (std::size_t i = 0; i < first_repairs.size(); ++i) {
        expect(first_repairs[i].filename() == second_repairs[i].filename() &&
                   read_text(first_repairs[i]) == read_text(second_repairs[i]),
               "peredur: one seed writes byte-identical PSP repairs twice");
    }
    for (const auto& repair : first_repairs) {
        expect(repair.extension() == ".psp",
               "peredur: a PSP run writes PSP repairs");
    }
}

TEST_IN("driver_peredur", test_peredur_repairs_fretish) {
    const TempDir dir("e2e_peredur_fretish");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_with_tlsf_key).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", out.string(), "--config",
                    config, "--seed", "5", "--repair-summary"});
    expect(run.m_exit_code == 0, "peredur: a FRETISH run exits zero");
    expect(repair_files(out).empty() ||
               contains(run.m_output, "\nrepair_0.json\n  "),
           "peredur: --repair-summary lists what a FRETISH repair changed");
    expect(contains(run.m_output, "Done in"),
           "peredur: the FRETISH run prints its closing line");
    const nlohmann::json manifest =
        expect_run_manifest(out, input, 5, "peredur/fretish");
    expect(contains(run.m_output,
                    "config key tlsf.mutation.p_temporal is read "
                    "only on the TLSF path"),
           "peredur: a FRETISH run warns about a changed TLSF-only key");
    const nlohmann::json& config_block = manifest.at("config");
    expect(config_block.at("tlsf").at("mutation").at("p_temporal").is_null(),
           "peredur: a FRETISH manifest records TLSF-only keys as null");
    expect(config_block.at("mutation").at("p_trigger").is_number(),
           "peredur: a FRETISH manifest records the FRETISH keys");
    for (const auto& repair : repair_files(out)) {
        expect(repair.extension() == ".json",
               "peredur: a FRETISH run writes FRETISH repairs");
        expect(nlohmann::json::parse(read_text(repair)).contains("guarantees"),
               "peredur: each repair parses as a specification");
    }
}

// A FRETISH specification with fixed raw-LTL entries on both sides: they lower
// to their formulas, the search leaves them alone, and every repair writes
// them back as the entries they were read from.
const char* const k_fretish_fixed = R"J({
  "assumptions": [
    { "fixed": "G(F(req))", "weakenable": false }
  ],
  "guarantees": [
    {
      "condition": "req",
      "condition-type": "continual",
      "response": "grant",
      "timing": { "type": "Immediately" }
    },
    {
      "condition": "true",
      "condition-type": "continual",
      "response": "!grant",
      "timing": { "type": "Immediately" }
    },
    { "fixed": "G(req -> X(grant)) & (grant W req)" }
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)J";

TEST_IN("driver_peredur", test_peredur_keeps_fixed_fretish_entries) {
    const TempDir dir("e2e_peredur_fretish_fixed");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_fixed).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_with_tlsf_key).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const DriverRun lowered = run_driver("ltl", {input});
    expect(contains(lowered.m_output,
                    "Fixed: (G((req) -> (X(grant)))) & ((grant) W (req))"),
           "ltl: a fixed entry prints as its formula");
    const DriverRun verdict = run_driver("realize", {input});
    expect(contains(verdict.m_output, "UNREALIZABLE"),
           "realize: the fixed guarantee joins the conflict");

    const DriverRun run =
        run_driver("peredur", {"--input", input, "--output-dir", out.string(),
                               "--config", config, "--seed", "1"});
    expect(run.m_exit_code == 0, "peredur: a run with fixed entries exits 0");
    const std::vector<std::filesystem::path> repairs = repair_files(out);
    expect(!repairs.empty(), "peredur: the fixed-entry spec is repaired");
    for (const auto& repair : repairs) {
        const nlohmann::json written = nlohmann::json::parse(read_text(repair));
        expect(written.at("assumptions").at(0) ==
                   nlohmann::json{{"fixed", "G(F(req))"}},
               "peredur: a repair writes the fixed assumption back");
        bool kept = false;
        for (const nlohmann::json& guarantee : written.at("guarantees")) {
            kept = kept ||
                   guarantee ==
                       nlohmann::json{{"fixed",
                                       "(G((req) -> (X(grant)))) & ((grant) W "
                                       "(req))"}};
        }
        expect(kept, "peredur: a repair writes the fixed guarantee back");
        const DriverRun reloaded = run_driver("realize", {repair.string()});
        expect(contains(reloaded.m_output, "REALIZABLE") &&
                   !contains(reloaded.m_output, "UNREALIZABLE"),
               "realize: a written repair reloads and is realizable");
    }
}

// A Spot directory whose ltlf2dfa, the counting path's translator, kills
// itself with SIGKILL, as the kernel's out-of-memory kill does to a
// determinisation that exhausts a campaign's memory cap. Every other tool is
// the real one. Each counting call is killed, so every changed requirement
// pair, the original's own included, comes back unknown. Raised as an error,
// that dropped the whole generation and aborted the run at
// max_scoring_failure_rate.
TEST_IN("driver_peredur", test_peredur_survives_a_killed_ltlf2dfa) {
    const TempDir dir("e2e_peredur_killed_ltlf2dfa");
    const std::filesystem::path bin = dir.path() / "spot-bin";
    std::filesystem::create_directories(bin);
    for (const char* tool : {"ltlsynt", "ltlfilt", "autfilt", "ltl2tgba"}) {
        std::filesystem::create_symlink(
            std::filesystem::path(spot_bin_dir()) / tool, bin / tool);
    }
    const std::filesystem::path fake =
        write_text(bin / "ltlf2dfa", "#!/bin/sh\nkill -KILL $$\n");
    std::filesystem::permissions(fake, std::filesystem::perms::owner_all);
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_with_tlsf_key).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    // No other thread reads the environment here.
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    setenv("PEREDUR_SPOT_BIN_DIR", bin.c_str(), 1);
    const DriverRun run =
        run_driver("peredur", {"--input", input, "--output-dir", out.string(),
                               "--config", config, "--seed", "5"});
    // No other thread reads the environment here.
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    unsetenv("PEREDUR_SPOT_BIN_DIR");
    expect(run.m_exit_code == 0,
           "peredur: a run whose ltlf2dfa is killed exits zero");
    // The server is on by default, and refused here because the tools come
    // from PEREDUR_SPOT_BIN_DIR alone; a config that never asked for it must
    // not warn.
    expect(!contains(run.m_output, "runtime.spot_server is on, but"),
           "peredur: the default server falls back to execs quietly");
    expect(contains(run.m_output, "Done in"),
           "peredur: a run whose ltlf2dfa is killed reaches its closing line");
    const nlohmann::json manifest =
        expect_run_manifest(out, input, 5, "peredur/fretish");
    expect(manifest.at("tool_calls").at("ltl2tgba").at("killed").get<int>() > 0,
           "peredur: run.json counts the killed ltlf2dfa execs");
}

// The run's Spot calls through spot-forkserver. Each tool child starts from
// one zygote heap, so an answer is a function of its request alone and one seed
// still writes one set of repairs, whichever server answered which call.
TEST_IN("driver_peredur", test_peredur_is_deterministic_under_the_spot_server) {
    const TempDir dir("e2e_peredur_spot_server");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish).string();
    const std::string config =
        write_text(dir.path() / "config.toml",
                   std::string(k_config_with_tlsf_key) + "spot_server = true\n")
            .string();
    const bool have_server = !spot_server_path_source().m_path.empty();
    std::vector<std::filesystem::path> runs;
    for (const char* name : {"first", "second"}) {
        const std::filesystem::path out = dir.path() / name;
        std::filesystem::create_directories(out);
        const DriverRun run = run_driver(
            "peredur", {"--input", input, "--output-dir", out.string(),
                        "--config", config, "--seed", "5"});
        expect(run.m_exit_code == 0,
               "peredur: a run under the Spot server exits zero");
        const nlohmann::json manifest =
            nlohmann::json::parse(read_text(out / "run.json"));
        expect(
            manifest.at("config").at("runtime").at("spot_server").get<bool>(),
            "peredur: the manifest echoes spot_server");
        const nlohmann::json& server =
            manifest.at("external_tools").at("spot_server");
        expect(server.at("active").get<bool>() == have_server,
               "peredur: the manifest says whether the server answered");
        if (have_server) {
            expect(
                manifest.at("spot_server").at("requests").get<std::size_t>() >
                    0,
                "peredur: the Spot calls went through the server");
            expect(
                manifest.at("spot_server").at("failures").get<std::size_t>() ==
                    0,
                "peredur: no call fell back to an exec");
        } else {
            expect(contains(run.m_output, "runtime.spot_server is on, but"),
                   "peredur: a build without a server warns that it is off");
        }
        runs.push_back(out);
    }
    const std::vector<std::filesystem::path> first = repair_files(runs[0]);
    const std::vector<std::filesystem::path> second = repair_files(runs[1]);
    expect(first.size() == second.size(),
           "peredur: one seed under the server writes the same number of "
           "repairs twice");
    for (std::size_t i = 0; i < first.size() && i < second.size(); ++i) {
        expect(read_text(first[i]) == read_text(second[i]),
               "peredur: one seed under the server writes byte-identical "
               "repairs twice");
    }
}

TEST_IN("driver_peredur", test_peredur_rejects_bad_arguments) {
    const TempDir dir("e2e_peredur_args");
    const std::string input =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();

    // An unknown flag is refused rather than ignored, which is what stops a
    // campaign silently running without the knob it thought it set.
    const DriverRun unknown = run_driver(
        "peredur", {"--input", input, "--output-dir", dir.string(), "--bogus"});
    expect(unknown.m_exit_code != 0, "peredur: an unknown flag is refused");
    expect(contains(unknown.m_output, "--bogus"),
           "peredur: the refusal names the flag it did not accept");

    const DriverRun no_output = run_driver("peredur", {"--input", input});
    expect(no_output.m_exit_code != 0,
           "peredur: a run without --output-dir is refused");

    const DriverRun missing =
        run_driver("peredur", {"--input", (dir.path() / "absent.tlsf").string(),
                               "--output-dir", dir.string()});
    expect(missing.m_exit_code != 0,
           "peredur: an input that is not there is refused");
}

TEST_IN("driver_realize", test_realize_decides_both_ways) {
    const TempDir dir("e2e_realize");
    const std::string unrealizable =
        write_text(dir.path() / "unrealizable.tlsf", k_unrealizable).string();
    const std::string realizable =
        write_text(dir.path() / "realizable.tlsf", k_realizable).string();

    const DriverRun one = run_driver("realize", {unrealizable});
    expect(one.m_exit_code == 0, "realize: a single input exits zero");
    expect(contains(one.m_output, "UNREALIZABLE"),
           "realize: the unrealizable specification is reported as such");

    const DriverRun other = run_driver("realize", {realizable});
    expect(contains(other.m_output, "REALIZABLE") &&
               !contains(other.m_output, "UNREALIZABLE"),
           "realize: the weakened specification is realizable");

    // Several inputs at once switch the output to one labelled line each,
    // which is the shape a script reads back.
    const DriverRun both = run_driver("realize", {unrealizable, realizable});
    expect(both.m_exit_code == 0, "realize: several inputs exit zero");
    expect(contains(both.m_output, unrealizable + ": UNREALIZABLE"),
           "realize: each line names the file it decided");
    expect(contains(both.m_output, realizable + ": REALIZABLE"),
           "realize: each line carries that file's verdict");

    const DriverRun absent =
        run_driver("realize", {(dir.path() / "absent.tlsf").string()});
    expect(absent.m_exit_code != 0, "realize: an unreadable input is refused");
}

TEST_IN("driver_ltl", test_ltl_lowers_both_formats) {
    const TempDir dir("e2e_ltl");
    const std::string tlsf =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const std::string fretish =
        write_text(dir.path() / "spec.json", k_fretish).string();

    const DriverRun lowered = run_driver("ltl", {tlsf});
    expect(lowered.m_exit_code == 0, "ltl: a TLSF input exits zero");
    expect(contains(lowered.m_output, "GUARANTEE:"),
           "ltl: the TLSF sections are named");
    expect(contains(lowered.m_output, "G((req) -> (X(grant)))"),
           "ltl: each guarantee is printed as LTL");
    expect(contains(lowered.m_output, "combined LTL:"),
           "ltl: the whole lowering is printed too");

    const DriverRun requirements = run_driver("ltl", {fretish});
    expect(requirements.m_exit_code == 0, "ltl: a FRETISH input exits zero");
    expect(contains(requirements.m_output, "[guarantee]"),
           "ltl: each FRETISH requirement is labelled");
    expect(contains(requirements.m_output, "LTL:"),
           "ltl: each FRETISH requirement carries its lowering");

    const DriverRun absent =
        run_driver("ltl", {(dir.path() / "absent.tlsf").string()});
    expect(absent.m_exit_code != 0, "ltl: an unreadable input is refused");
}

TEST_IN("driver_mucs", test_mucs_extracts_a_core) {
    const TempDir dir("e2e_mucs");
    const std::string unrealizable =
        write_text(dir.path() / "unrealizable.tlsf", k_unrealizable).string();
    const std::string realizable =
        write_text(dir.path() / "realizable.tlsf", k_realizable).string();
    const std::string fretish =
        write_text(dir.path() / "spec.json", k_fretish).string();

    const DriverRun core = run_driver("mucs", {unrealizable});
    expect(core.m_exit_code == 0, "mucs: an unrealizable input exits zero");
    expect(contains(core.m_output, "core: 2 of 2 guarantee-side formulae"),
           "mucs: both guarantees are needed for the conflict");
    expect(contains(core.m_output, "[GUARANTEE] G((req) -> (X(grant)))"),
           "mucs: the core names the formulae it holds");

    const DriverRun none = run_driver("mucs", {realizable});
    expect(none.m_exit_code == 0, "mucs: a realizable input exits zero");
    expect(contains(none.m_output, "REALIZABLE (no core)"),
           "mucs: a realizable input has no core to report");

    // FRETISH is refused rather than half-handled: the extraction works over
    // TLSF guarantee-side sections, which FRETISH JSON has no equivalent of.
    const DriverRun wrong_format = run_driver("mucs", {fretish});
    expect(wrong_format.m_exit_code != 0, "mucs: FRETISH JSON is refused");
    expect(contains(wrong_format.m_output, ".tlsf"),
           "mucs: the refusal says which format it wanted");
}

TEST_IN("driver_compare", test_compare_orders_repairs_against_ideals) {
    const TempDir dir("e2e_compare");
    const std::filesystem::path repairs = dir.path() / "repairs";
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(repairs / "repair_0.tlsf", k_realizable);
    write_text(ideals / "add_assumption.tlsf", k_realizable);

    const DriverRun run = run_driver("compare", {"--repairs", repairs.string(),
                                                 "--ideals", ideals.string()});
    expect(run.m_exit_code == 0, "compare: a run over one pair exits zero");
    expect(contains(run.m_output, "equivalent to add_assumption.tlsf"),
           "compare: a repair identical to the ideal is equivalent to it");
    expect(contains(run.m_output, "Summary: 1 equivalent"),
           "compare: the summary counts the relation it found");

    // The unrealizable original is strictly stronger than its own weakening,
    // which is the relation the search is trying to move away from.
    const std::filesystem::path stronger = dir.path() / "stronger";
    write_text(stronger / "repair_0.tlsf", k_unrealizable);
    const DriverRun ordered = run_driver(
        "compare",
        {"--repairs", stronger.string(), "--ideals", ideals.string()});
    expect(ordered.m_exit_code == 0, "compare: the second run exits zero");
    expect(contains(ordered.m_output, "Summary: 0 equivalent"),
           "compare: the original is not equivalent to its weakening");

    const DriverRun absent =
        run_driver("compare", {"--repairs", (dir.path() / "absent").string(),
                               "--ideals", ideals.string()});
    expect(absent.m_exit_code != 0,
           "compare: a repairs directory that is not there is refused");
}

// --no-spot-server only moves where the Spot calls run, so compare, realize
// and mucs print what they print through the server.
TEST_IN("driver_compare", test_spot_server_flag_keeps_the_answers) {
    if (spot_server_path_source().m_path.empty()) {
        return;
    }
    const TempDir dir("e2e_spot_server_flag");
    const std::filesystem::path repairs = dir.path() / "repairs";
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(repairs / "repair_0.tlsf", k_unrealizable);
    write_text(repairs / "repair_1.tlsf", k_realizable);
    write_text(ideals / "add_assumption.tlsf", k_realizable);

    const std::vector<std::string> args = {"--repairs", repairs.string(),
                                           "--ideals", ideals.string()};
    std::vector<std::string> exec_args = args;
    exec_args.emplace_back("--no-spot-server");
    const DriverRun served = run_driver("compare", args);
    const DriverRun plain = run_driver("compare", exec_args);
    expect(plain.m_exit_code == 0, "compare: --no-spot-server exits zero");
    expect(served.m_output == plain.m_output,
           "compare: --no-spot-server prints the same relations");

    const std::string spec = (repairs / "repair_0.tlsf").string();
    const DriverRun real_served = run_driver("realize", {spec});
    const DriverRun real_plain =
        run_driver("realize", {"--no-spot-server", spec});
    expect(real_plain.m_exit_code == 0, "realize: --no-spot-server exits zero");
    expect(real_served.m_output == real_plain.m_output &&
               contains(real_plain.m_output, "UNREALIZABLE"),
           "realize: --no-spot-server prints the same verdict");

    const DriverRun core_served = run_driver("mucs", {spec});
    const DriverRun core_plain = run_driver("mucs", {"--no-spot-server", spec});
    expect(core_plain.m_exit_code == 0 &&
               core_plain.m_output == core_served.m_output,
           "mucs: --no-spot-server extracts the same core");
}

TEST_IN("driver_lint_ideals", test_lint_ideals_checks_a_subject) {
    const TempDir dir("e2e_lint_ideals");
    const std::filesystem::path good = dir.path() / "good";
    write_text(good / "spec.tlsf", k_unrealizable);
    write_text(good / "fixes" / "add_assumption.tlsf", k_realizable);

    const DriverRun passing = run_driver("lint-ideals", {good.string()});
    expect(passing.m_exit_code == 0,
           "lint-ideals: a subject whose ideal passes exits zero");
    expect(contains(passing.m_output, "add_assumption.tlsf"),
           "lint-ideals: the table names each ideal");
    expect(contains(passing.m_output, "0 ideal(s) failed at least one check"),
           "lint-ideals: nothing is reported against a good ideal");

    // The unrealizable specification as its own ideal: a weakening of itself,
    // reachable, well separated and non-trivial, and unrealizable, so exactly
    // one column fails.
    const std::filesystem::path bad = dir.path() / "bad";
    write_text(bad / "spec.tlsf", k_unrealizable);
    write_text(bad / "fixes" / "still_unrealizable.tlsf", k_unrealizable);

    const DriverRun failing = run_driver("lint-ideals", {bad.string()});
    expect(failing.m_exit_code == 1,
           "lint-ideals: a subject with a failing ideal exits one");
    expect(contains(failing.m_output, "FAIL"),
           "lint-ideals: the failing check is marked in the table");
    expect(contains(failing.m_output, "1 ideal(s) failed at least one check"),
           "lint-ideals: the footer counts the failures");

    const DriverRun absent =
        run_driver("lint-ideals", {(dir.path() / "absent").string()});
    expect(absent.m_exit_code == 2,
           "lint-ideals: a subject that is not there is a load error");
}

// signal_tracer reads its frames from stdin, which execute_and_capture leaves
// as the test process's own — under ctest that is whatever invoked it, so the
// driver's input would be neither empty nor under this suite's control. The
// piped spawn is how a caller states it: closing the write end immediately is
// a trace of no frames, which is the deterministic half of a crash report. The
// frames are the part that depends on where the crash happened.
std::string run_signal_tracer(const std::vector<std::string>& arguments) {
    std::vector<std::string> argv{std::string(PEREDUR_DRIVER_DIR) +
                                  "/signal_tracer"};
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    const PipedChild child =
        spawn_piped_child(argv, ParentDeathPolicy::KillWithParentThread,
                          ExecutableLookup::AbsolutePath);
    close(child.m_write_fd);
    const std::pair<std::string, bool> read =
        read_until_eof(child.m_read_fd, k_deadline);
    expect(!read.second, "signal_tracer: answered within its deadline");
    close(child.m_read_fd);
    reap_with_grace(child.m_pid, milliseconds{1'000});
    return read.first;
}

TEST_IN("driver_signal_tracer", test_signal_tracer_writes_a_report) {
    const TempDir dir("e2e_signal_tracer");
    const std::filesystem::path report = dir.path() / "crash.txt";

    const std::string streamed =
        run_signal_tracer({report.string(), "6", "4242", "seed=1 spec=probe"});
    expect(streamed.empty(),
           "signal_tracer: a named report file takes the whole report");
    const std::string written = read_text(report);
    expect(contains(written, "=== CRASH REPORT ==="),
           "signal_tracer: the report is written to the named file");
    expect(contains(written, "Signal: SIGABRT (6)"),
           "signal_tracer: the signal number is translated to its name");
    expect(contains(written, "PID:    4242"),
           "signal_tracer: the crashed process is identified");
    expect(contains(written, "seed=1 spec=probe"),
           "signal_tracer: the crash metadata is carried through");
    expect(contains(written, "Stack trace:"),
           "signal_tracer: the trace section is written even when empty");

    // A second crash appends rather than replacing: a run that dies twice must
    // not lose the first report.
    run_signal_tracer({report.string(), "11", "4243", ""});
    const std::string appended = read_text(report);
    expect(contains(appended, "PID:    4242") &&
               contains(appended, "PID:    4243"),
           "signal_tracer: a second report is appended to the first");
    expect(contains(appended, "Signal: SIGSEGV (11)"),
           "signal_tracer: the second signal is named too");
}

TEST_IN("driver_maximal", test_maximal_reports_both_formats) {
    const TempDir dir("e2e_maximal");

    // The unrealizable specification implies its own weakening and not the
    // reverse, so the pair has one maximal member; the third file is a copy of
    // the second and collapses into it before any solver call.
    const std::filesystem::path tlsf = dir.path() / "tlsf";
    write_text(tlsf / "original.tlsf", k_unrealizable);
    write_text(tlsf / "weaker.tlsf", k_realizable);
    write_text(tlsf / "weaker_again.tlsf", k_realizable);

    const DriverRun tlsf_run = run_driver("maximal", {tlsf.string()});
    expect(tlsf_run.m_exit_code == 0, "maximal: a TLSF directory exits zero");
    expect(contains(tlsf_run.m_output, "files      3") &&
               contains(tlsf_run.m_output, "distinct   2"),
           "maximal: structural duplicates collapse before the sweep");
    expect(contains(tlsf_run.m_output, "maximal    1") &&
               contains(tlsf_run.m_output, "classes    1"),
           "maximal: the weakening is dominated by the specification it came "
           "from");
    expect(contains(tlsf_run.m_output, "class 0  ") &&
               contains(tlsf_run.m_output, "original.tlsf"),
           "maximal: the survivor is named by its file");

    // A model file written by one call is read by the next, which reports the
    // same survivors.
    const std::string models = (dir.path() / "models.json").string();
    const DriverRun first =
        run_driver("maximal", {tlsf.string(), "--model-cache", models});
    expect(first.m_exit_code == 0 && contains(first.m_output, "loaded 0 ") &&
               std::filesystem::exists(models),
           "maximal: the first call writes the model file");
    const DriverRun second =
        run_driver("maximal", {tlsf.string(), "--model-cache", models});
    expect(second.m_exit_code == 0 && !contains(second.m_output, "loaded 0 ") &&
               contains(second.m_output, "model_cache loaded "),
           "maximal: the second call reads the first call's models");
    expect(contains(second.m_output, "maximal    1") &&
               contains(second.m_output, "original.tlsf"),
           "maximal: the model file changes no survivor");

    // The FRETISH half, over a directory shaped like a run's output: the
    // repairs carry a fitness block and the manifest sits beside them. Reading
    // the manifest as a specification would land in the report as an unparsed
    // file, so its absence from the counts is the assertion.
    const std::filesystem::path fretish = dir.path() / "fretish";
    write_text(fretish / "repair_0.json", k_fretish);
    write_text(fretish / "repair_1.json", k_fretish_weaker);
    write_text(fretish / "run.json", "{\"schema_version\": 25}\n");
    write_text(fretish / "harness.json", "{\"outcome\": \"exited\"}\n");

    const DriverRun fretish_run = run_driver("maximal", {fretish.string()});
    expect(fretish_run.m_exit_code == 0,
           "maximal: a FRETISH directory exits zero");
    expect(contains(fretish_run.m_output, "files      2") &&
               contains(fretish_run.m_output, "distinct   2"),
           "maximal: the run's records are not read as repairs");
    expect(!contains(fretish_run.m_output, "unparsed"),
           "maximal: nothing in a run output directory fails to parse");
    expect(contains(fretish_run.m_output, "maximal    1") &&
               contains(fretish_run.m_output, "repair_0.json"),
           "maximal: the full specification dominates the one that dropped a "
           "guarantee");

    // Nothing of either extension, so the format falls through to FRETISH and
    // the refusal names what it looked for.
    const std::filesystem::path empty = dir.path() / "empty";
    std::filesystem::create_directories(empty);
    const DriverRun nothing = run_driver("maximal", {empty.string()});
    expect(nothing.m_exit_code != 0,
           "maximal: a directory holding no specifications is refused");
    expect(contains(nothing.m_output, ".json"),
           "maximal: the refusal says which extension it wanted");
}

// A FRETISH specification that is unrealizable over an input: the environment
// can raise `req`, which demands a `grant` the second guarantee forbids. The
// FRETISH k_fretish above is realizable, so the FRETISH halves of realize,
// compare and lint-ideals need this one to see both verdicts.
const char* const k_fretish_unrealizable = R"({
  "assumptions": [],
  "guarantees": [
    {
      "condition": "req",
      "condition-type": "trigger",
      "response": "grant",
      "timing": { "type": "Immediately" }
    },
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!grant",
      "timing": { "type": "Always" }
    }
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

// The assumption that closes the gap: an environment that never requests.
// Realizable, and a weakening of the specification above.
const char* const k_fretish_assumed = R"({
  "assumptions": [
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!req",
      "timing": { "type": "Always" }
    }
  ],
  "guarantees": [
    {
      "condition": "req",
      "condition-type": "trigger",
      "response": "grant",
      "timing": { "type": "Immediately" }
    },
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!grant",
      "timing": { "type": "Always" }
    }
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

// k_fretish_assumed without its second guarantee, so strictly weaker than it.
const char* const k_fretish_assumed_weaker = R"({
  "assumptions": [
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!req",
      "timing": { "type": "Always" }
    }
  ],
  "guarantees": [
    {
      "condition": "req",
      "condition-type": "trigger",
      "response": "grant",
      "timing": { "type": "Immediately" }
    }
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

// k_fretish_assumed with a third guarantee, which no operator can produce from
// the two-guarantee original.
const char* const k_fretish_extra_guarantee = R"({
  "assumptions": [
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!req",
      "timing": { "type": "Always" }
    }
  ],
  "guarantees": [
    {
      "condition": "req",
      "condition-type": "trigger",
      "response": "grant",
      "timing": { "type": "Immediately" }
    },
    {
      "condition": "true",
      "condition-type": "trigger",
      "response": "!grant",
      "timing": { "type": "Always" }
    },
    {
      "condition": "req",
      "condition-type": "trigger",
      "response": "grant",
      "timing": { "type": "NextTimepoint" }
    }
  ],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

// k_unrealizable with its input renamed to `Req`. ltlsynt's --ins never
// matches an uppercase name, so every driver that decides realizability has
// to refuse it at load.
const char* const k_uppercase_input = R"(INFO {
  TITLE:       "alternating grant"
  DESCRIPTION: "an input name ltlsynt cannot match"
  SEMANTICS:   Mealy
  TARGET:      Mealy
}

MAIN {
  INPUTS { Req; }
  OUTPUTS { grant; }
  GUARANTEES {
    G(Req -> X grant);
    G(grant -> X !grant);
  }
}
)";

// k_unrealizable's first guarantee as a disjunction: a different spelling of
// the same specification, which only a solver call can tell is equivalent.
const char* const k_unrealizable_respelled = R"(INFO {
  TITLE:       "alternating grant"
  DESCRIPTION: "unrealizable, spelled differently"
  SEMANTICS:   Mealy
  TARGET:      Mealy
}

MAIN {
  INPUTS { req; }
  OUTPUTS { grant; }
  GUARANTEES {
    G(!req || X grant);
    G(grant -> X !grant);
  }
}
)";

// k_unrealizable over another input name, so it shares no alphabet with it.
const char* const k_unrealizable_renamed = R"(INFO {
  TITLE:       "alternating grant"
  DESCRIPTION: "unrealizable, over another input"
  SEMANTICS:   Mealy
  TARGET:      Mealy
}

MAIN {
  INPUTS { ask; }
  OUTPUTS { grant; }
  GUARANTEES {
    G(ask -> X grant);
    G(grant -> X !grant);
  }
}
)";

const char* const k_config_small = R"([genetic]
generations = 2
population_size = 8

[runtime]
parallel = 1
)";

// With the implication filter off nothing streams, and the final screen is
// deduplication alone.
const char* const k_config_no_implication = R"([genetic]
generations = 2
population_size = 8

[filters]
run_implication = false

[runtime]
parallel = 1
)";

// k_config_small with the output climb off.
const char* const k_config_no_climb = R"([genetic]
generations = 2
population_size = 8

[filters]
climb_output = false

[runtime]
parallel = 1
)";

// k_config_small with the output climb on.
const char* const k_config_climb = R"([genetic]
generations = 2
population_size = 16

[filters]
climb_output = true

[runtime]
parallel = 1
)";

// examples/mode-arbiter, whose search at k_config_climb and seed 1 gates a
// repair that the climb strengthens into one no generation accumulated.
const char* const k_fretish_climbable = R"json({
  "assumptions": [
    {
      "condition": "true",
      "condition-type": "continual",
      "response": "!(degraded & maintenance)",
      "timing": { "type": "Always" },
      "weakenable": false
    }
  ],
  "guarantees": [
    {
      "condition": "request",
      "condition-type": "continual",
      "response": "grant",
      "timing": { "type": "Immediately" },
      "scope": { "type": "NotIn", "mode": "degraded" }
    },
    {
      "condition": "request",
      "condition-type": "continual",
      "response": "grant",
      "timing": { "type": "WithinTicks", "ticks": 2 },
      "scope": { "type": "In", "mode": "degraded" }
    },
    {
      "condition": "true",
      "condition-type": "continual",
      "response": "!grant",
      "timing": { "type": "Always" },
      "scope": { "type": "In", "mode": "maintenance" }
    }
  ],
  "in_atoms": ["request"],
  "out_atoms": ["grant"],
  "modes": ["degraded", "maintenance"]
}
)json";

// Long enough that the run is still searching whenever the signal lands.
const char* const k_config_endless = R"([genetic]
generations = 1000000
population_size = 8

[runtime]
parallel = 1
)";

TEST_IN("driver_peredur", test_peredur_prints_help) {
    for (const char* flag : {"--help", "-h"}) {
        const DriverRun run = run_driver("peredur", {flag});
        expect(run.m_exit_code == 0,
               std::string("peredur: ") + flag + " exits zero");
        expect(contains(run.m_output, "Usage:") &&
                   contains(run.m_output, "--output-dir <dir>"),
               std::string("peredur: ") + flag + " prints the usage");
    }
}

TEST_IN("driver_peredur", test_peredur_rejects_bad_values) {
    const TempDir dir("e2e_peredur_values");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_unrealizable).string();
    const std::string out = dir.string();

    for (const char* seed : {"abc", "-1"}) {
        const DriverRun run = run_driver(
            "peredur", {"--input", input, "--output-dir", out, "--seed", seed});
        expect(run.m_exit_code == 1,
               std::string("peredur: --seed ") + seed + " is refused");
        expect(contains(run.m_output, "Invalid --seed value"),
               std::string("peredur: the refusal of --seed ") + seed +
                   " says why");
    }

    const DriverRun format = run_driver(
        "peredur", {"--input", input, "--output-dir", out, "--format", "yaml"});
    expect(format.m_exit_code == 1, "peredur: an unknown --format is refused");
    expect(contains(format.m_output, "Unknown --format value: 'yaml'"),
           "peredur: the refusal names the format it did not accept");

    const DriverRun no_dir = run_driver(
        "peredur",
        {"--input", input, "--output-dir", (dir.path() / "absent").string()});
    expect(no_dir.m_exit_code == 1,
           "peredur: an output directory that is not there is refused");
    expect(contains(no_dir.m_output, "Output directory does not exist"),
           "peredur: the refusal says the output directory is missing");

    const std::string broken =
        write_text(dir.path() / "broken.toml", "[genetic\n").string();
    const DriverRun parse = run_driver(
        "peredur", {"--input", input, "--output-dir", out, "--config", broken});
    expect(parse.m_exit_code == 1, "peredur: a malformed config is refused");
    expect(contains(parse.m_output, "TOML parse error"),
           "peredur: the refusal says the config did not parse");

    const DriverRun absent = run_driver(
        "peredur", {"--input", input, "--output-dir", out, "--config",
                    (dir.path() / "absent.toml").string()});
    expect(absent.m_exit_code == 1,
           "peredur: a config file that is not there is refused");
    expect(contains(absent.m_output, "file does not exist"),
           "peredur: the refusal says the config file is missing");
}

TEST_IN("driver_peredur", test_peredur_rejects_unusable_inputs) {
    const TempDir dir("e2e_peredur_inputs");
    const std::string out = dir.string();

    const std::string malformed =
        write_text(dir.path() / "malformed.json", "{\"guarantees\": [")
            .string();
    const DriverRun parse =
        run_driver("peredur", {"--input", malformed, "--output-dir", out});
    expect(parse.m_exit_code == 1,
           "peredur: a FRETISH input that does not parse is refused");
    expect(contains(parse.m_output, "JSON parse error"),
           "peredur: the refusal says the input did not parse");

    // Refused on both front ends, before any realizability verdict is made.
    const std::string upper_tlsf =
        write_text(dir.path() / "upper.tlsf", k_uppercase_input).string();
    const DriverRun tlsf =
        run_driver("peredur", {"--input", upper_tlsf, "--output-dir", out});
    expect(tlsf.m_exit_code == 1,
           "peredur: a TLSF input with an uppercase input name is refused");
    expect(contains(tlsf.m_output, "input 'Req' contains an uppercase letter"),
           "peredur: the TLSF refusal names the unsafe atom");

    nlohmann::json upper = nlohmann::json::parse(k_fretish_unrealizable);
    upper["in_atoms"] = {"Req"};
    upper["guarantees"][0]["condition"] = "Req";
    const std::string upper_fretish =
        write_text(dir.path() / "upper.json", upper.dump()).string();
    const DriverRun json =
        run_driver("peredur", {"--input", upper_fretish, "--output-dir", out});
    expect(json.m_exit_code == 1,
           "peredur: a FRETISH input with an uppercase input name is refused");
    expect(contains(json.m_output, "contains an uppercase letter"),
           "peredur: the FRETISH refusal names the unsafe atom");
}

TEST_IN("driver_peredur", test_peredur_format_overrides_the_extension) {
    const TempDir dir("e2e_peredur_format");
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_small).string();

    // TLSF under an extension that would otherwise select FRETISH.
    const std::string text =
        write_text(dir.path() / "spec.txt", k_unrealizable).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);
    const DriverRun tlsf = run_driver(
        "peredur", {"--input", text, "--output-dir", out.string(), "--config",
                    config, "--seed", "1", "--format", "tlsf"});
    expect(tlsf.m_exit_code == 0,
           "peredur: --format tlsf reads a .txt input as TLSF");
    expect_run_manifest(out, text, 1, "peredur/format");
    for (const auto& repair : repair_files(out)) {
        expect(repair.extension() == ".tlsf",
               "peredur: --format tlsf writes TLSF repairs");
    }

    // And the reverse: a .tlsf file read as FRETISH JSON does not parse.
    const std::string tlsf_file =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const DriverRun fretish =
        run_driver("peredur", {"--input", tlsf_file, "--output-dir",
                               out.string(), "--format", "fretish"});
    expect(fretish.m_exit_code == 1,
           "peredur: --format fretish reads a .tlsf input as JSON");
    expect(contains(fretish.m_output, "JSON parse error"),
           "peredur: TLSF read as FRETISH fails to parse");
}

// The seed is drawn when --seed is absent, and the run has to print the one it
// drew and record the same one, or the run cannot be reproduced.
std::size_t printed_seed(const std::string& output) {
    const std::string marker = "Seed: ";
    const std::size_t position = output.find(marker);
    expect(position != std::string::npos, "peredur: the run prints its seed");
    if (position == std::string::npos) {
        return 0;
    }
    return std::stoull(output.substr(position + marker.size()));
}

TEST_IN("driver_peredur", test_peredur_reports_on_request) {
    const TempDir dir("e2e_peredur_reports");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_unrealizable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_small).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", out.string(), "--config",
                    config, "--diagnostics", "--cpu-report"});
    expect(run.m_exit_code == 0, "peredur: a run with every report exits zero");
    const std::size_t seed = printed_seed(run.m_output);
    const nlohmann::json manifest =
        nlohmann::json::parse(read_text(out / "run.json"));
    expect(manifest.at("seed").get<std::size_t>() == seed,
           "peredur: a drawn seed is the one the manifest records");

    expect(contains(run.m_output, "Tool timing report:") &&
               contains(run.m_output, "Cache report:"),
           "peredur: --diagnostics prints the tool and cache reports");
    expect(contains(run.m_output, "CPU attribution (wall "),
           "peredur: --cpu-report prints the CPU attribution");
}

TEST_IN("driver_peredur", test_peredur_tlsf_reports_on_request) {
    const TempDir dir("e2e_peredur_tlsf_reports");
    const std::string input =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_small).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", out.string(), "--config",
                    config, "--seed", "4", "--diagnostics", "--cpu-report"});
    expect(run.m_exit_code == 0, "peredur: a TLSF run with reports exits zero");
    expect(contains(run.m_output, "Tool timing report:") &&
               contains(run.m_output, "CPU attribution (wall "),
           "peredur: a TLSF run prints the reports it was asked for");
    expect_run_manifest(out, input, 4, "peredur/tlsf-reports");
}

TEST_IN("driver_peredur", test_peredur_filters_without_implication) {
    const TempDir dir("e2e_peredur_dedup");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_unrealizable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_no_implication)
            .string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", out.string(), "--config",
                    config, "--seed", "4", "--diagnostics"});
    expect(run.m_exit_code == 0,
           "peredur: a run with the implication filter off exits zero");
    expect(contains(run.m_output, "final/dedup") &&
               !contains(run.m_output, "final/implication"),
           "peredur: the final screen reports deduplication alone");
    expect_run_manifest(out, input, 4, "peredur/dedup");
}

// Every repair_N.json is a gate-passing specification the run accumulated, so
// `accumulated/index.tsv` names a file holding it; a climbed repair once
// reached the output without one. `accumulated/maximal.tsv` lists the maximal
// accumulated files, which need not be the repairs: the output is drawn from
// the final population alone, and an accumulated repair it lost can subsume
// one it kept.
void expect_repairs_accumulated(const std::filesystem::path& out) {
    const std::filesystem::path accumulated = out / "accumulated";
    const auto files_named_in = [&accumulated](const std::string& listing_name,
                                               const std::string& header) {
        std::vector<nlohmann::json> listed;
        std::istringstream listing(read_text(accumulated / listing_name));
        std::string line;
        std::getline(listing, line);
        expect(line == header,
               "peredur: " + listing_name + " leads with its header");
        while (std::getline(listing, line)) {
            const std::string file = line.substr(0, line.find('\t'));
            listed.push_back(
                nlohmann::json::parse(read_text(accumulated / file)));
        }
        return listed;
    };
    const std::vector<nlohmann::json> indexed =
        files_named_in("index.tsv", "file\tgeneration\telapsed_s");
    const std::vector<nlohmann::json> maximal =
        files_named_in("maximal.tsv", "file");
    expect(!maximal.empty() || repair_files(out).empty(),
           "peredur: maximal.tsv lists a file wherever a repair was written");
    for (const std::filesystem::path& repair : repair_files(out)) {
        nlohmann::json spec = nlohmann::json::parse(read_text(repair));
        spec.erase("fitness");
        expect(std::find(indexed.begin(), indexed.end(), spec) != indexed.end(),
               "peredur: index.tsv names a file holding " +
                   repair.filename().string());
    }
}

// Off, the climb counts nothing. On, it climbs every gated repair, a fixed
// seed still writes the same repairs, and the climbed ones are accumulated.
TEST_IN("driver_peredur", test_peredur_climbs_its_output) {
    const TempDir dir("e2e_peredur_climb");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_unrealizable).string();
    const std::string off_config =
        write_text(dir.path() / "off.toml", k_config_no_climb).string();
    const std::string on_config =
        write_text(dir.path() / "on.toml", k_config_climb).string();
    const auto run_into = [&input](const std::string& config,
                                   const std::filesystem::path& out) {
        std::filesystem::create_directories(out);
        const DriverRun run = run_driver(
            "peredur", {"--input", input, "--output-dir", out.string(),
                        "--config", config, "--seed", "4", "--diagnostics"});
        expect(run.m_exit_code == 0, "peredur: a climb run exits zero");
        return expect_run_manifest(out, input, 4, "peredur/climb");
    };
    const nlohmann::json off = run_into(off_config, dir.path() / "off");
    expect(off.at("climb").at("climbed").get<std::size_t>() == 0,
           "peredur: with the climb off, nothing is climbed");
    expect(!off.at("config").at("filters").at("climb_output").get<bool>(),
           "peredur: the manifest records the climb as off");

    const nlohmann::json first = run_into(on_config, dir.path() / "first");
    run_into(on_config, dir.path() / "second");
    const std::vector<std::filesystem::path> repairs =
        repair_files(dir.path() / "first");
    expect(repairs.empty() ||
               first.at("climb").at("climbed").get<std::size_t>() > 0,
           "peredur: a run that wrote repairs climbed them");
    expect(repairs.size() == repair_files(dir.path() / "second").size(),
           "peredur: a fixed seed climbs to the same number of repairs");
    for (const std::filesystem::path& repair : repairs) {
        expect(read_text(repair) ==
                   read_text(dir.path() / "second" / repair.filename()),
               "peredur: a fixed seed climbs to the same " +
                   repair.filename().string());
    }
    expect_repairs_accumulated(dir.path() / "first");
}

// A climbed repair the search never accumulated is still accumulated. Before
// the climb's results were accumulated, this run wrote one repair and listed
// none.
TEST_IN("driver_peredur", test_peredur_lists_climbed_repairs) {
    const TempDir dir("e2e_peredur_climb_listing");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_climbable).string();
    const std::string config =
        write_text(dir.path() / "climb.toml", k_config_climb).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);
    const DriverRun run =
        run_driver("peredur", {"--input", input, "--output-dir", out.string(),
                               "--config", config, "--seed", "1"});
    expect(run.m_exit_code == 0, "peredur: a climb run exits zero");
    expect(!repair_files(out).empty(),
           "peredur: the climb run writes a repair to list");
    expect_repairs_accumulated(out);
}

// The repairs in @p dir as their specifications alone, without the fitness
// block, which a replay rescores.
std::set<std::string> repair_specifications(const std::filesystem::path& dir) {
    std::set<std::string> specs;
    for (const std::filesystem::path& path : repair_files(dir)) {
        nlohmann::json repair = nlohmann::json::parse(read_text(path));
        repair.erase("fitness");
        specs.insert(repair.dump());
    }
    return specs;
}

// A replay reads the run's search members and leaves out the climb's, and at
// three orders it climbs at least as often and writes a summary of the work.
// It no longer reproduces the run's repairs: the run's output comes from its
// final population, which it does not record, and the replay climbs from the
// maximal accumulated repairs instead.
TEST_IN("driver_climb_replay", test_climb_replay_reproduces_a_run) {
    const TempDir dir("e2e_climb_replay");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_climbable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_climb).string();
    const std::filesystem::path run_dir = dir.path() / "run";
    std::filesystem::create_directories(run_dir);
    const DriverRun run = run_driver(
        "peredur", {"--input", input, "--output-dir", run_dir.string(),
                    "--config", config, "--seed", "1"});
    expect(run.m_exit_code == 0, "climb-replay: the run exits zero");
    // The replay reads the config beside the run, as a campaign leaves it.
    write_text(run_dir / "config.toml", k_config_climb);

    const auto replay = [&run_dir](std::size_t orders,
                                   const std::filesystem::path& out) {
        const DriverRun replayed = run_driver(
            "climb-replay", {"--run", run_dir.string(), "--orders",
                             std::to_string(orders), "--out", out.string()});
        expect(replayed.m_exit_code == 0,
               "climb-replay: a replay exits zero:\n" + replayed.m_output);
        return nlohmann::json::parse(read_text(out / "summary.json"));
    };
    const nlohmann::json one = replay(1, dir.path() / "one");
    expect(!repair_files(run_dir).empty(),
           "climb-replay: the run writes a repair to replay");
    expect(!repair_specifications(dir.path() / "one").empty(),
           "climb-replay: one order writes repairs");
    expect(one.at("members_in").get<std::size_t>() > 0 &&
               one.at("climb_files_skipped").get<std::size_t>() > 0,
           "climb-replay: the search's members are read and the climb's "
           "left out");
    expect(one.at("config_differences").empty(),
           "climb-replay: the config reads as the run recorded it, got " +
               one.at("config_differences").dump());

    const nlohmann::json three = replay(3, dir.path() / "three");
    expect(three.at("orders").get<std::size_t>() == 3,
           "climb-replay: the summary records the orders");
    expect(three.at("climb").at("queries").get<std::size_t>() >=
               one.at("climb").at("queries").get<std::size_t>(),
           "climb-replay: more orders ask at least as many queries");
    expect(three.at("repairs_out").get<std::size_t>() > 0,
           "climb-replay: three orders write repairs");
}

TEST_IN("driver_climb_replay", test_climb_replay_rejects_bad_arguments) {
    const TempDir dir("e2e_climb_replay_args");
    for (const std::vector<std::string>& args :
         std::vector<std::vector<std::string>>{
             {"--run", dir.path().string(), "--orders", "0", "--out",
              (dir.path() / "out").string()},
             {"--run", dir.path().string(), "--out",
              (dir.path() / "out").string()},
             {"--run", dir.path().string(), "--orders", "1", "--out",
              (dir.path() / "out").string(), "--bogus"},
             {"--run", (dir.path() / "missing").string(), "--orders", "1",
              "--out", (dir.path() / "out").string()}}) {
        expect(run_driver("climb-replay", args).m_exit_code == 1,
               "climb-replay: bad arguments exit 1");
    }
}

// The crash log lands in a `crashes/` directory under the working directory,
// named after the crashed process, which is this test's own working directory.
std::vector<std::filesystem::path> crash_logs_of(pid_t pid) {
    const std::filesystem::path crashes =
        std::filesystem::current_path() / "crashes";
    const std::string prefix = "crash_" + std::to_string(pid) + "_";
    std::vector<std::filesystem::path> found;
    if (!std::filesystem::is_directory(crashes)) {
        return found;
    }
    for (const auto& entry : std::filesystem::directory_iterator(crashes)) {
        if (entry.path().filename().string().rfind(prefix, 0) == 0) {
            found.push_back(entry.path());
        }
    }
    return found;
}

// Reads @p read_fd until @p marker has appeared, the writer closes it, or the
// deadline passes, and returns what was read.
std::string read_until_marker(int read_fd, const std::string& marker) {
    std::string output;
    std::array<char, 4096> buffer{};
    const auto give_up = std::chrono::steady_clock::now() + k_deadline;
    while (output.find(marker) == std::string::npos &&
           std::chrono::steady_clock::now() < give_up) {
        struct pollfd pfd{};
        pfd.fd = read_fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        const ssize_t n_read = read(read_fd, buffer.data(), buffer.size());
        if (n_read <= 0) {
            break;
        }
        output.append(buffer.data(), static_cast<std::size_t>(n_read));
    }
    return output;
}

TEST_IN("driver_peredur", test_peredur_writes_a_crash_report) {
    const TempDir dir("e2e_peredur_crash");
    const std::string input =
        write_text(dir.path() / "spec.json", k_fretish_unrealizable).string();
    const std::string config =
        write_text(dir.path() / "config.toml", k_config_endless).string();
    const std::filesystem::path out = dir.path() / "out";
    std::filesystem::create_directories(out);

    const PipedChild child = spawn_piped_child(
        {std::string(PEREDUR_DRIVER_DIR) + "/peredur", "--input", input,
         "--output-dir", out.string(), "--config", config, "--seed", "7"},
        ParentDeathPolicy::KillWithParentThread,
        ExecutableLookup::AbsolutePath);
    close(child.m_write_fd);

    // The seed is printed, and flushed, after the handler is installed and the
    // seed registered, so seeing it is the earliest moment a signal is a crash
    // rather than a kill. A signal sent before then takes the default action
    // and leaves no report.
    const std::string announced =
        read_until_marker(child.m_read_fd, "Seed: 7\n");
    expect(contains(announced, "Seed: 7\n"),
           "peredur: the endless run reached its search");
    // The search builds the thread pool as it starts. glibc blocks every
    // signal in the thread calling pthread_create, so a process-directed
    // signal lands on the new worker, and TSan aborts on a thread it has not
    // yet attached. The main thread holds the signal pending until it unblocks.
#ifdef __linux__
    syscall(SYS_tgkill, child.m_pid, child.m_pid, SIGSEGV);
#else
    kill(child.m_pid, SIGSEGV);
#endif

    const std::pair<std::string, bool> read =
        read_until_eof(child.m_read_fd, k_deadline);
    expect(!read.second, "peredur: the crashed run closed its output");
    close(child.m_read_fd);
    reap_with_grace(child.m_pid, milliseconds{1'000});

    const std::vector<std::filesystem::path> logs = crash_logs_of(child.m_pid);
    expect(logs.size() == 1, "peredur: a crash writes one report");
    for (const auto& log : logs) {
        const std::string report = read_text(log);
        // Removed before anything is asserted: left behind by a failure, it
        // would read as a real crash of this build.
        std::filesystem::remove(log);
        expect(contains(report, "=== CRASH REPORT ==="),
               "peredur: the report carries its heading");
        expect(contains(report, "Signal: SIGSEGV (11)"),
               "peredur: the report names the signal");
        expect(contains(report, "PID:    " + std::to_string(child.m_pid)),
               "peredur: the report names the crashed process");
        expect(contains(report, "Input:            " + input),
               "peredur: the report names the input");
        expect(contains(report, "  Seed:           7"),
               "peredur: the report carries the seed that reproduces it");
        expect(contains(report, "Stack trace:"),
               "peredur: the report carries a stack trace");
    }
}

// Waits up to `limit` for `pid` to exit and returns its wait status, or kills
// and reaps it and returns -1.
int wait_for_exit(pid_t pid, milliseconds limit) {
    const auto give_up = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < give_up) {
        int status = 0;
        const pid_t reaped = waitpid(pid, &status, WNOHANG);
        if (reaped == pid) {
            return status;
        }
        if (reaped < 0) {
            return -1;
        }
        struct pollfd none{};
        none.fd = -1;
        poll(&none, 0, 20);
    }
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return -1;
}

// SIGTERM mid-search, as run_experiments.py sends at its cap: the run writes a
// stats-only run.json and exits 143, on each front end.
TEST_IN("driver_peredur", test_peredur_writes_a_killed_manifest) {
    struct FrontEnd {
        const char* m_name;
        const char* m_file;
        const char* m_text;
    };
    for (const FrontEnd& front :
         {FrontEnd{"tlsf", "spec.tlsf", k_unrealizable},
          FrontEnd{"fretish", "spec.json", k_fretish_unrealizable},
          FrontEnd{"psp", "spec.psp", k_psp_arbiter}}) {
        const std::string label = std::string("peredur/") + front.m_name;
        const TempDir dir(std::string("e2e_peredur_killed_") + front.m_name);
        const std::string input =
            write_text(dir.path() / front.m_file, front.m_text).string();
        const std::string config =
            write_text(dir.path() / "config.toml", k_config_endless).string();
        const std::filesystem::path out = dir.path() / "out";
        std::filesystem::create_directories(out);

        const PipedChild child = spawn_piped_child(
            {std::string(PEREDUR_DRIVER_DIR) + "/peredur", "--input", input,
             "--output-dir", out.string(), "--config", config, "--seed", "5"},
            ParentDeathPolicy::KillWithParentThread,
            ExecutableLookup::AbsolutePath);
        close(child.m_write_fd);
        const std::string announced =
            read_until_marker(child.m_read_fd, "Seed: 5\n");
        expect(contains(announced, "Seed: 5\n"),
               label + ": the endless run reached its search");
        // Into the search: the first gate-passing candidate is accumulated.
        const std::filesystem::path index = out / "accumulated" / "index.tsv";
        const auto give_up = std::chrono::steady_clock::now() + k_deadline;
        while (std::chrono::steady_clock::now() < give_up &&
               (!std::filesystem::exists(index) ||
                std::filesystem::file_size(index) == 0)) {
            struct pollfd none{};
            none.fd = -1;
            poll(&none, 0, 20);
        }
        // To the main thread, as test_peredur_writes_a_crash_report explains.
#ifdef __linux__
        syscall(SYS_tgkill, child.m_pid, child.m_pid, SIGTERM);
#else
        kill(child.m_pid, SIGTERM);
#endif
        const std::pair<std::string, bool> read =
            read_until_eof(child.m_read_fd, k_deadline);
        close(child.m_read_fd);
        // Not const: macOS's WIFEXITED and WEXITSTATUS cast away const.
        // NOLINTNEXTLINE(misc-const-correctness)
        int status = wait_for_exit(child.m_pid, milliseconds{30'000});
        expect(status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 143,
               label + ": SIGTERM ends the run with status 143");
        expect(!read.second, label + ": the killed run closed its output");

        const std::filesystem::path manifest_path = out / "run.json";
        expect(std::filesystem::exists(manifest_path),
               label + ": a killed run writes run.json");
        if (!std::filesystem::exists(manifest_path)) {
            continue;
        }
        const nlohmann::json manifest =
            nlohmann::json::parse(read_text(manifest_path));
        expect(manifest.at("stopped_by") == "killed",
               label + ": the manifest says the run was killed");
        expect(manifest.at("seed").get<int>() == 5 &&
                   manifest.at("input").get<std::string>() == input,
               label + ": the manifest names its seed and input");
        expect(manifest.at("wall_s").is_number() &&
                   manifest.at("generations_run").is_number(),
               label + ": the manifest reports how far the search got");
        for (const char* name :
             {"n_repairs", "n_accumulated_repairs", "final_front",
              "finish_wall_s", "finish_wait_pre_climb_s",
              "finish_wait_post_climb_s", "input_screen",
              "input_screen_error"}) {
            expect(manifest.at(name).is_null(),
                   label + ": a killed manifest has a null " + name);
        }
        expect(
            manifest.at("tool_calls").at("ltlsynt").at("calls").get<int>() > 0,
            label + ": the manifest keeps the run's counters");
        expect(manifest.at("config").at("runtime").at("parallel") == 1,
               label + ": the manifest records the config");
        expect(repair_files(out).empty(),
               label + ": a killed run writes no repairs");
    }
}

TEST_IN("driver_realize", test_realize_decides_fretish) {
    const TempDir dir("e2e_realize_fretish");
    const std::string unrealizable =
        write_text(dir.path() / "unrealizable.json", k_fretish_unrealizable)
            .string();
    const std::string realizable =
        write_text(dir.path() / "realizable.json", k_fretish_assumed).string();

    const DriverRun one = run_driver("realize", {unrealizable});
    expect(one.m_exit_code == 0 && contains(one.m_output, "UNREALIZABLE"),
           "realize: the unrealizable FRETISH specification is reported");

    const DriverRun both = run_driver("realize", {unrealizable, realizable});
    expect(both.m_exit_code == 0, "realize: several FRETISH inputs exit zero");
    expect(contains(both.m_output, unrealizable + ": UNREALIZABLE") &&
               contains(both.m_output, realizable + ": REALIZABLE"),
           "realize: each FRETISH line carries its file's verdict");

    // A file that does not parse fails the whole run, and among several the
    // message names the one that failed.
    const std::string malformed =
        write_text(dir.path() / "malformed.json", "{\"guarantees\": [")
            .string();
    const DriverRun broken = run_driver("realize", {malformed, realizable});
    expect(broken.m_exit_code == 1,
           "realize: an input that does not parse fails the run");
    expect(contains(broken.m_output, malformed + ": JSON parse error"),
           "realize: the failure names the file that did not parse");
}

// When unused codes named no value and a domain constraint in REQUIRE
// excluded them, the environment could move to one at t+1, which broke the
// assumptions only at t+1 while a guarantee owed at t still read the code.
// Spectra has no such move, and each of these is realisable there. Now every
// code decodes as a value. The second reads the code two steps on, through a
// PREV shift.
TEST_IN("driver_realize", test_realize_keeps_spectra_codes_valid) {
    const TempDir dir("e2e_realize_spectra_domain");
    const std::string copy =
        write_text(dir.path() / "copy.spectra",
                   "module Copy\ntype T = {A, B, C};\nenv T e;\nsys T s;\n"
                   "gar G next(s) = next(e);\n")
            .string();
    const std::string shifted =
        write_text(dir.path() / "shifted.spectra",
                   "module Shifted\ntype T = {A, B, C};\nenv T e;\nsys T s;\n"
                   "gar G PREV(true) -> next(s) = next(e);\n")
            .string();
    std::string robot = read_text(std::filesystem::path(PEREDUR_EXAMPLES_DIR) /
                                  "spectra-syntech/SYNTECH17/all_realizable/"
                                  "roboticarm_Robot_234.spectra");
    const auto replace = [&robot](const std::string& from,
                                  const std::string& into) {
        const std::size_t pos = robot.find(from);
        expect(pos != std::string::npos, "realize: the base holds " + from);
        if (pos != std::string::npos) {
            robot.replace(pos, from.size(), into);
        }
    };
    replace("asm G next(task) = HANOI;", "asm G (next(task) = EXCHANGE);");
    replace("asm G !hanoiIsMoving -> hanoiSaveAll;",
            "asm G (!hanoiIsMoving -> (hanoiSaveAll | (t2 != BLUE)));");
    const std::string edited =
        write_text(dir.path() / "robot.spectra", robot).string();

    const DriverRun run = run_driver("realize", {copy, shifted, edited});
    expect(
        run.m_exit_code == 0 && contains(run.m_output, copy + ": REALIZABLE"),
        "realize: copying an env enumeration one step on is realisable: " +
            run.m_output);
    expect(contains(run.m_output, shifted + ": REALIZABLE"),
           "realize: copying it two steps on is realisable: " + run.m_output);
    expect(contains(run.m_output, edited + ": REALIZABLE"),
           "realize: the edited roboticarm_Robot_234 is realisable: " +
               run.m_output);
}

TEST_IN("driver_realize", test_realize_refuses_unsafe_atoms) {
    const TempDir dir("e2e_realize_atoms");
    const std::string upper =
        write_text(dir.path() / "upper.tlsf", k_uppercase_input).string();
    const DriverRun run = run_driver("realize", {upper});
    expect(run.m_exit_code == 1,
           "realize: an uppercase input name is refused rather than decided");
    expect(contains(run.m_output, "input 'Req' contains an uppercase letter"),
           "realize: the refusal names the unsafe atom");
}

TEST_IN("driver_realize", test_realize_prints_usage) {
    const DriverRun bare = run_driver("realize", {});
    expect(bare.m_exit_code == 1, "realize: no input is a usage error");
    expect(contains(bare.m_output, "Usage:"),
           "realize: a usage error prints the usage");
    const DriverRun help = run_driver("realize", {"--help"});
    expect(help.m_exit_code == 0 && contains(help.m_output, "Usage:"),
           "realize: --help prints the usage and exits zero");
}

// --timeout bounds ltlsynt and never changes a verdict it reaches; 0 is the
// unbounded single attempt realize made before it read a budget.
TEST_IN("driver_realize", test_realize_timeout_keeps_the_verdict) {
    const TempDir dir("e2e_realize_timeout");
    const std::string spec =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const DriverRun plain = run_driver("realize", {spec});
    const DriverRun unbounded = run_driver("realize", {"--timeout", "0", spec});
    const DriverRun bounded = run_driver("realize", {spec, "--timeout", "30"});
    expect(unbounded.m_exit_code == 0 && bounded.m_exit_code == 0,
           "realize: --timeout 0 and --timeout 30 exit zero");
    expect(unbounded.m_output == plain.m_output &&
               bounded.m_output == plain.m_output,
           "realize: --timeout prints the same verdict\n--- default:\n" +
               plain.m_output + "--- --timeout 0:\n" + unbounded.m_output +
               "--- --timeout 30:\n" + bounded.m_output);
    const DriverRun bad = run_driver("realize", {"--timeout", "soon", spec});
    expect(bad.m_exit_code == 1 && contains(bad.m_output, "--timeout"),
           "realize: a --timeout that is not whole seconds is refused");

    const DriverRun core = run_driver("mucs", {spec});
    const DriverRun core_unbounded =
        run_driver("mucs", {"--timeout", "0", spec});
    expect(core_unbounded.m_exit_code == 0 &&
               core_unbounded.m_output == core.m_output,
           "mucs: --timeout 0 extracts the same core\n--- default (exit " +
               std::to_string(core.m_exit_code) + "):\n" + core.m_output +
               "--- --timeout 0 (exit " +
               std::to_string(core_unbounded.m_exit_code) + "):\n" +
               core_unbounded.m_output);
    const DriverRun core_bad = run_driver("mucs", {spec, "--timeout"});
    expect(core_bad.m_exit_code == 1,
           "mucs: a --timeout with no value is refused");
}

TEST_IN("driver_ltl", test_ltl_labels_several_inputs) {
    const TempDir dir("e2e_ltl_several");
    const std::string tlsf =
        write_text(dir.path() / "spec.tlsf", k_unrealizable).string();
    const std::string fretish =
        write_text(dir.path() / "assumed.json", k_fretish_assumed).string();

    const DriverRun run = run_driver("ltl", {tlsf, fretish});
    expect(run.m_exit_code == 0, "ltl: several inputs exit zero");
    expect(contains(run.m_output, tlsf + ":\n") &&
               contains(run.m_output, fretish + ":\n"),
           "ltl: each input's block is headed by its path");
    expect(contains(run.m_output, "[assumption]"),
           "ltl: FRETISH assumptions are labelled as such");
    expect(contains(run.m_output, "G(!(req))"),
           "ltl: each FRETISH assumption carries its lowering");

    const DriverRun bare = run_driver("ltl", {});
    expect(bare.m_exit_code == 1 && contains(bare.m_output, "Usage:"),
           "ltl: no input is a usage error");
}

TEST_IN("driver_mucs", test_mucs_refuses_unusable_inputs) {
    const TempDir dir("e2e_mucs_inputs");
    const std::string upper =
        write_text(dir.path() / "upper.tlsf", k_uppercase_input).string();
    const DriverRun run = run_driver("mucs", {upper});
    expect(run.m_exit_code == 1, "mucs: an uppercase input name is refused");
    expect(contains(run.m_output, "contains an uppercase letter"),
           "mucs: the refusal names the unsafe atom");

    const DriverRun bare = run_driver("mucs", {});
    expect(bare.m_exit_code == 1 && contains(bare.m_output, "Usage:"),
           "mucs: no input is a usage error");
}

TEST_IN("driver_compare", test_compare_orders_fretish_repairs) {
    const TempDir dir("e2e_compare_fretish");
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(ideals / "assumed.json", k_fretish_assumed);

    // A run's output directory, records included: neither run.json nor
    // harness.json is a repair.
    const std::filesystem::path same = dir.path() / "same";
    write_text(same / "repair_0.json", k_fretish_assumed);
    write_text(same / "run.json", "{\"schema_version\": 25}\n");
    write_text(same / "harness.json", "{\"outcome\": \"exited\"}\n");
    const DriverRun equivalent = run_driver(
        "compare", {"--repairs", same.string(), "--ideals", ideals.string()});
    expect(equivalent.m_exit_code == 0,
           "compare: a FRETISH run over one pair exits zero");
    expect(contains(equivalent.m_output, "equivalent to assumed.json"),
           "compare: a FRETISH repair identical to the ideal is equivalent");
    expect(contains(equivalent.m_output, "Summary: 1 equivalent"),
           "compare: the run's records are not compared as repairs");

    // The unrealizable original implies the ideal and not the reverse; the
    // ideal with a guarantee dropped is implied by it and not the reverse.
    const std::filesystem::path ordered = dir.path() / "ordered";
    write_text(ordered / "repair_0.json", k_fretish_unrealizable);
    write_text(ordered / "repair_1.json", k_fretish_assumed_weaker);
    const DriverRun both = run_driver("compare", {"--repairs", ordered.string(),
                                                  "--ideals", ideals.string()});
    expect(both.m_exit_code == 0, "compare: the ordered run exits zero");
    expect(contains(both.m_output, "strictly stronger than assumed.json"),
           "compare: the original is strictly stronger than its weakening");
    expect(contains(both.m_output, "strictly weaker than assumed.json"),
           "compare: a dropped guarantee is strictly weaker than the ideal");
    expect(contains(both.m_output,
                    "Summary: 0 equivalent, 1 strictly stronger, 1 strictly "
                    "weaker"),
           "compare: the summary counts each relation once");
}

TEST_IN("driver_compare", test_compare_rejects_bad_arguments) {
    const TempDir dir("e2e_compare_args");
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(ideals / "assumed.json", k_fretish_assumed);
    const std::filesystem::path empty = dir.path() / "empty";
    std::filesystem::create_directories(empty);

    const DriverRun bare = run_driver("compare", {});
    expect(bare.m_exit_code == 1 && contains(bare.m_output, "Usage:"),
           "compare: no directories is a usage error");

    const DriverRun unknown =
        run_driver("compare", {"--repairs", empty.string(), "--bogus"});
    expect(unknown.m_exit_code == 1 &&
               contains(unknown.m_output, "Unknown argument: --bogus"),
           "compare: an unknown flag is refused by name");

    const DriverRun nothing = run_driver(
        "compare", {"--repairs", empty.string(), "--ideals", ideals.string()});
    expect(nothing.m_exit_code == 1,
           "compare: a repairs directory with nothing in it is refused");
    expect(contains(nothing.m_output, "No .json files found in"),
           "compare: the refusal says which extension it wanted");
}

TEST_IN("driver_maximal", test_maximal_settled_and_no_quotient) {
    const TempDir dir("e2e_maximal_settled");
    const std::filesystem::path specs = dir.path() / "specs";
    const std::filesystem::path original = specs / "original.tlsf";
    const std::filesystem::path weaker = specs / "weaker.tlsf";
    write_text(original, k_unrealizable);
    write_text(weaker, k_realizable);

    // A settled survivor still dominates a new file, and the survivor is
    // listed as a member with no class when the quotient is skipped.
    const DriverRun grown = run_driver(
        "maximal",
        {weaker.string(), "--settled", original.string(), "--no-quotient"});
    expect(grown.m_exit_code == 0, "maximal --settled: exits zero");
    expect(contains(grown.m_output, "files      2") &&
               contains(grown.m_output, "maximal    1"),
           "maximal --settled: a new file is checked against the settled one");
    expect(contains(grown.m_output, "member  ") &&
               contains(grown.m_output, "original.tlsf") &&
               !contains(grown.m_output, "classes"),
           "maximal --no-quotient: survivors are listed with no class");

    // No pair of settled files is asked: told the pair is an antichain, the
    // sweep keeps both even though one implies the other. That is the
    // contract a caller relies on to skip the pairs it has already decided.
    const DriverRun trusted =
        run_driver("maximal", {"--settled", original.string(), "--settled",
                               weaker.string(), "--no-quotient"});
    expect(
        trusted.m_exit_code == 0 && contains(trusted.m_output, "maximal    2"),
        "maximal --settled: no pair of settled files is asked");

    // A file passed both ways is read once, as settled.
    const DriverRun twice =
        run_driver("maximal", {specs.string(), "--settled", original.string()});
    expect(contains(twice.m_output, "files      2") &&
               contains(twice.m_output, "maximal    1") &&
               contains(twice.m_output, "classes    1"),
           "maximal --settled: a settled file in a directory is not read "
           "twice");
}

TEST_IN("driver_maximal", test_maximal_reports_unparsed_and_equivalent) {
    const TempDir dir("e2e_maximal_mixed");
    const std::filesystem::path specs = dir.path() / "specs";
    write_text(specs / "original.tlsf", k_unrealizable);
    write_text(specs / "respelled.tlsf", k_unrealizable_respelled);
    write_text(specs / "garbage.tlsf", "garbage\n");

    // Two spellings of one specification are distinct files and one class,
    // and a file that does not parse is counted rather than fatal.
    const DriverRun run = run_driver(
        "maximal", {specs.string(), "--jobs", "2", "--timeout", "5"});
    expect(run.m_exit_code == 0,
           "maximal: a directory with an unparsed file still exits zero");
    expect(contains(run.m_output, "files      2") &&
               contains(run.m_output, "distinct   2"),
           "maximal: the two spellings are distinct before the solver");
    expect(contains(run.m_output, "maximal    1") &&
               contains(run.m_output, "classes    1"),
           "maximal: equivalent spellings leave one maximal member");
    expect(contains(run.m_output, "unparsed   1"),
           "maximal: the file that did not parse is counted");
    expect(contains(run.m_output, "garbage.tlsf: TLSF parse error"),
           "maximal: the file that did not parse is named");

    write_text(specs / "renamed.tlsf", k_unrealizable_renamed);
    const DriverRun mixed = run_driver("maximal", {specs.string()});
    expect(mixed.m_exit_code == 0, "maximal: mixed alphabets still exit zero");
    expect(contains(mixed.m_output, "the input set mixes signal alphabets"),
           "maximal: mixed alphabets are warned about");
}

TEST_IN("driver_maximal", test_maximal_rejects_bad_arguments) {
    const TempDir dir("e2e_maximal_args");
    const std::filesystem::path specs = dir.path() / "specs";
    write_text(specs / "original.tlsf", k_unrealizable);

    const DriverRun bare = run_driver("maximal", {});
    expect(bare.m_exit_code == 1 && contains(bare.m_output, "Usage:"),
           "maximal: no inputs is a usage error");

    const DriverRun zero =
        run_driver("maximal", {specs.string(), "--jobs", "0"});
    expect(zero.m_exit_code == 1 &&
               contains(zero.m_output, "--jobs expects a positive integer"),
           "maximal: --jobs 0 is refused");

    const DriverRun no_value =
        run_driver("maximal", {specs.string(), "--timeout"});
    expect(no_value.m_exit_code == 1 &&
               contains(no_value.m_output, "--timeout expects a value"),
           "maximal: --timeout without a value is refused");

    const DriverRun unknown =
        run_driver("maximal", {specs.string(), "--bogus"});
    expect(unknown.m_exit_code == 1 &&
               contains(unknown.m_output, "unknown argument: --bogus"),
           "maximal: an unknown flag is refused by name");
}

TEST_IN("driver_lint_ideals", test_lint_ideals_checks_a_fretish_subject) {
    const TempDir dir("e2e_lint_ideals_fretish");
    const std::filesystem::path subject = dir.path() / "subject";
    write_text(subject / "spec.json", k_fretish_unrealizable);
    write_text(subject / "fixes" / "assumed.json", k_fretish_assumed);
    write_text(subject / "fixes" / "dropped.json", k_fretish_assumed_weaker);
    write_text(subject / "fixes" / "extra.json", k_fretish_extra_guarantee);

    const DriverRun run = run_driver("lint-ideals", {subject.string()});
    expect(
        run.m_exit_code == 1,
        "lint-ideals: a FRETISH subject with an unreachable ideal exits one");
    expect(contains(run.m_output, "subject (3 ideals)"),
           "lint-ideals: the heading names the subject and counts its ideals");
    expect(contains(run.m_output, "no operator adds to the guarantee list"),
           "lint-ideals: an ideal with an extra guarantee is unreachable");
    expect(contains(run.m_output, "1 ideal(s) failed at least one check"),
           "lint-ideals: only the unreachable ideal fails");
    expect(contains(run.m_output,
                    "assumed.json is strictly stronger than dropped.json"),
           "lint-ideals: a sibling's weakening is reported as redundant");
}

TEST_IN("driver_lint_ideals", test_lint_ideals_rejects_bad_subjects) {
    const TempDir dir("e2e_lint_ideals_subjects");

    const DriverRun bare = run_driver("lint-ideals", {});
    expect(bare.m_exit_code == 2 && contains(bare.m_output, "Usage:"),
           "lint-ideals: no subject is a usage error");

    const std::filesystem::path no_fixes = dir.path() / "no_fixes";
    write_text(no_fixes / "spec.json", k_fretish_unrealizable);
    const DriverRun none = run_driver("lint-ideals", {no_fixes.string()});
    expect(
        none.m_exit_code == 0 && contains(none.m_output, "no_fixes: no ideals"),
        "lint-ideals: a subject without ideals passes and says so");

    const std::filesystem::path no_spec = dir.path() / "no_spec";
    std::filesystem::create_directories(no_spec);
    const DriverRun missing = run_driver("lint-ideals", {no_spec.string()});
    expect(missing.m_exit_code == 2 &&
               contains(missing.m_output, "no spec.tlsf or spec.json"),
           "lint-ideals: a directory without a specification is a load error");

    const std::filesystem::path malformed = dir.path() / "malformed";
    write_text(malformed / "spec.json", "{\"guarantees\": [");
    const DriverRun broken = run_driver("lint-ideals", {malformed.string()});
    expect(broken.m_exit_code == 2 &&
               contains(broken.m_output, "JSON parse error"),
           "lint-ideals: a specification that does not parse is a load error");
}

// Two PSP specifications over one alphabet: "grant always holds" implies
// "every req is answered by a grant", and not the reverse.
const char* const k_psp_strong = R"({
  "assumptions": [],
  "guarantees": [{ "pattern": "universality", "s": "grant" }],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

const char* const k_psp_weak = R"({
  "assumptions": [],
  "guarantees": [{ "pattern": "response", "p": "req", "s": "grant" }],
  "in_atoms": ["req"],
  "out_atoms": ["grant"]
}
)";

TEST_IN("driver_ltl", test_ltl_lowers_a_psp_specification) {
    const TempDir dir("e2e_ltl_psp");
    const std::string spec =
        write_text(dir.path() / "spec.psp", k_psp_weak).string();
    const DriverRun run = run_driver("ltl", {spec});
    expect(run.m_exit_code == 0, "ltl: a PSP input exits zero");
    expect(contains(run.m_output,
                    "[guarantee] Globally, it is always the case that if req "
                    "holds, then grant eventually holds."),
           "ltl: each PSP requirement prints in structured English");
    expect(contains(run.m_output, "LTL: G(req -> F(grant))"),
           "ltl: each PSP requirement carries its lowering, unprefixed");

    const std::string upper = write_text(dir.path() / "upper.psp",
                                         replace_word(k_psp_weak, "req", "Req"))
                                  .string();
    const DriverRun refused = run_driver("ltl", {upper});
    expect(refused.m_exit_code == 1 && contains(refused.m_output, "uppercase"),
           "ltl: a PSP input with an uppercase input name is refused");
}

TEST_IN("driver_compare", test_compare_orders_psp_repairs) {
    const TempDir dir("e2e_compare_psp");
    const std::filesystem::path repairs = dir.path() / "repairs";
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(repairs / "repair_0.psp", k_psp_strong);
    write_text(ideals / "weak.psp", k_psp_weak);
    const DriverRun run = run_driver("compare", {"--repairs", repairs.string(),
                                                 "--ideals", ideals.string()});
    expect(run.m_exit_code == 0, "compare: a PSP pair exits zero");
    expect(contains(run.m_output, "strictly stronger than weak.psp"),
           "compare: a PSP repair is ordered against its ideal");
}

TEST_IN("driver_maximal", test_maximal_reports_psp) {
    const TempDir dir("e2e_maximal_psp");
    write_text(dir.path() / "strong.psp", k_psp_strong);
    write_text(dir.path() / "weak.psp", k_psp_weak);
    const DriverRun run = run_driver("maximal", {dir.path().string()});
    expect(run.m_exit_code == 0, "maximal: a PSP directory exits zero");
    expect(contains(run.m_output, "files      2") &&
               contains(run.m_output, "maximal    1") &&
               contains(run.m_output, "strong.psp"),
           "maximal: the weaker PSP specification is dominated");
}

TEST_IN("driver_lint_ideals", test_lint_ideals_checks_a_psp_subject) {
    const TempDir dir("e2e_lint_ideals_psp");
    const std::filesystem::path subject = dir.path() / "subject";
    write_text(subject / "spec.psp", k_psp_strong);
    write_text(subject / "fixes" / "weak.psp", k_psp_weak);
    const DriverRun run = run_driver("lint-ideals", {subject.string()});
    expect(run.m_exit_code == 0 && contains(run.m_output, "weak.psp") &&
               contains(run.m_output, "0 ideal(s) failed at least one check"),
           "lint-ideals: a PSP subject whose ideal passes exits zero");
}

// A Spectra pair, read through the TLSF path: `G grant` implies `GF grant`.
constexpr const char* k_spectra_strong =
    "module strong\nenv boolean req;\nsys boolean grant;\n"
    "asm GF req;\ngar G grant;\n";
constexpr const char* k_spectra_weak =
    "module weak\nenv boolean req;\nsys boolean grant;\n"
    "asm GF req;\ngar GF grant;\n";

// Directories of .spectra files are scanned as TLSF ones are; the scan once
// kept .tlsf files alone, so every comparison of the Spectra seeded corpus
// failed with "No .tlsf files found".
TEST_IN("driver_compare", test_compare_reads_spectra_directories) {
    const TempDir dir("e2e_compare_spectra");
    const std::filesystem::path repairs = dir.path() / "repairs";
    const std::filesystem::path ideals = dir.path() / "ideals";
    write_text(repairs / "m0.spectra", k_spectra_strong);
    write_text(ideals / "base.spectra", k_spectra_weak);
    const DriverRun run = run_driver("compare", {"--repairs", repairs.string(),
                                                 "--ideals", ideals.string()});
    // Under the strict semantics `G grant` is an ASSERT conjunct and
    // `GF grant` a GUARANTEE one, so the pair order finds them incomparable;
    // what matters here is that both files are read.
    expect(run.m_exit_code == 0 && contains(run.m_output, "m0.spectra") &&
               contains(run.m_output, "Summary: ") &&
               !contains(run.m_output, "No "),
           "compare: a Spectra repair is ordered against its ideal: " +
               run.m_output);
}

TEST_IN("driver_maximal", test_maximal_reads_a_spectra_directory) {
    const TempDir dir("e2e_maximal_spectra");
    write_text(dir.path() / "strong.spectra", k_spectra_strong);
    write_text(dir.path() / "weak.spectra", k_spectra_weak);
    const DriverRun run = run_driver("maximal", {dir.path().string()});
    expect(run.m_exit_code == 0 && contains(run.m_output, "files      2") &&
               !contains(run.m_output, "parse error"),
           "maximal: a Spectra directory is read: " + run.m_output);
}

TEST_IN("driver_lint_ideals", test_lint_ideals_checks_a_spectra_subject) {
    const TempDir dir("e2e_lint_ideals_spectra");
    const std::filesystem::path subject = dir.path() / "subject";
    write_text(subject / "spec.spectra", k_spectra_strong);
    write_text(subject / "fixes" / "base.spectra", k_spectra_weak);
    const DriverRun run = run_driver("lint-ideals", {subject.string()});
    expect(contains(run.m_output, "(1 ideals)") &&
               contains(run.m_output, "base.spectra"),
           "lint-ideals: a Spectra subject's ideal is linted: " + run.m_output);
}

// Registered after each driver's own tests, so each suite checks --version
// last.
TEST_IN("driver_peredur", test_peredur_reports_its_version) {
    expect_reports_version("peredur");
}

TEST_IN("driver_realize", test_realize_reports_its_version) {
    expect_reports_version("realize");
}

TEST_IN("driver_ltl", test_ltl_reports_its_version) {
    expect_reports_version("ltl");
}

TEST_IN("driver_mucs", test_mucs_reports_its_version) {
    expect_reports_version("mucs");
}

TEST_IN("driver_compare", test_compare_reports_its_version) {
    expect_reports_version("compare");
}

TEST_IN("driver_maximal", test_maximal_reports_its_version) {
    expect_reports_version("maximal");
}

TEST_IN("driver_lint_ideals", test_lint_ideals_reports_its_version) {
    expect_reports_version("lint-ideals");
}

}  // namespace
