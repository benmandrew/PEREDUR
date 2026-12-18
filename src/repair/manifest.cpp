#include "manifest.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "config/enum_names.hpp"
#include "config/keys.hpp"
#include "filter/correctness.hpp"
#include "filter/implication.hpp"
#include "filter/well_separation.hpp"
#include "fitness/function.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/status.hpp"
#include "fitness/trace_counter.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/breach_tiebreak.hpp"
#include "genetic/climb.hpp"
#include "genetic/deadline.hpp"
#include "genetic/demotion.hpp"
#include "genetic/diversity.hpp"
#include "genetic/generation.hpp"
#include "genetic/mutation.hpp"
#include "genetic/order_crossover.hpp"
#include "genetic/output_gate.hpp"
#include "genetic/pipeline.hpp"
#include "psp/mutation.hpp"
#include "psp/pipeline.hpp"
#include "runner/black.hpp"
#include "runner/breach.hpp"
#include "runner/ganak.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/tool_paths.hpp"
#include "solver_calls.hpp"
#include "version.hpp"

template <>
struct EnumNames<StopReason> {
    static constexpr std::array<std::pair<StopReason, const char*>, 3> k_names{
        {{StopReason::Generations, "generations"},
         {StopReason::Individuals, "individuals"},
         {StopReason::Deadline, "deadline"}}};
};

namespace {

// Bumped when a key changes meaning or leaves, so a reader can tell which
// shape it is holding. Each version is described under "Run manifest schema
// versions" in docs/dev/config-and-provenance.md.
constexpr int k_schema_version = 100;

// The budget's reason, except that a search the run deadline ended reads as
// stopped by it: under deadline_mode = "finish" the search stops before
// max_wall_s, which SearchBudget alone never sees pass.
StopReason stop_reason(const SearchBudget& budget) {
    const StopReason reason = budget.reason(StopReason::Generations);
    if (reason != StopReason::Individuals && DeadlineStats::stopped_search) {
        return StopReason::Deadline;
    }
    return reason;
}

nlohmann::json deadline_json(const Config& cfg) {
    if (cfg.genetic.deadline_mode != DeadlineMode::Finish) {
        return nullptr;
    }
    return {
        // Seconds from the start of the run to the cancellation of the search
        // and to the end time, after which pending checks answer unasked.
        {"stop_s", DeadlineStats::stop_s},
        {"end_s", DeadlineStats::end_s},
        {"stopped_search", DeadlineStats::stopped_search},
        // The generation discarded unfinished, null where none was, and how
        // long it had run.
        {"discarded_generation",
         DeadlineStats::discarded_generation == 0
             ? nlohmann::json(nullptr)
             : nlohmann::json(DeadlineStats::discarded_generation)},
        {"discarded_s", DeadlineStats::discarded_s},
        // From the cancellation to the search returning.
        {"cancel_latency_s", DeadlineStats::cancel_latency_s},
        // Checks the end time answered without a solver call: implication
        // checks read as not implied, climb steps as refused.
        {"unchecked_implications",
         DeadlineStats::unchecked_implications.load()},
        {"refused_climb_steps", DeadlineStats::refused_climb_steps.load()},
    };
}

// True for a key the @p input path does not read.
bool unread_on(const ConfigKey& entry, RepairInput input) {
    switch (entry.reader) {
        case KeyReader::Both:
            return false;
        case KeyReader::Fretish:
            return input != RepairInput::Fretish;
        case KeyReader::Tlsf:
            return input != RepairInput::Tlsf;
        case KeyReader::Psp:
            return input != RepairInput::Psp;
        case KeyReader::Ordered:
            return input == RepairInput::Tlsf;
    }
    return false;
}

// The climb's counts by step label, each as tried, accepted and queries.
nlohmann::json climb_by_step() {
    nlohmann::json by_step = nlohmann::json::object();
    for (const auto& [label, counts] : ClimbStats::by_step()) {
        by_step[label] = {{"tried", counts.tried},
                          {"accepted", counts.accepted},
                          {"queries", counts.queries}};
    }
    return by_step;
}

std::string utc_timestamp() {
    const std::time_t now =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm parts{};
    if (gmtime_r(&now, &parts) == nullptr) {
        return "";
    }
    std::array<char, 32> buffer{};
    if (std::strftime(buffer.data(), buffer.size(), "%Y-%m-%dT%H:%M:%SZ",
                      &parts) == 0) {
        return "";
    }
    return {buffer.data()};
}

// Counts distinct repair indices rather than files: the FRETISH path writes
// one repair_N.json per repair and the TLSF path writes repair_N.tlsf beside a
// repair_N.fitness.json, so counting files would double the TLSF total.
std::size_t count_repairs(const std::filesystem::path& dir) {
    std::error_code error;
    std::set<std::string> indices;
    for (const auto& entry : std::filesystem::directory_iterator(dir, error)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("repair_", 0) != 0) {
            continue;
        }
        const std::size_t dot = name.find('.');
        if (dot == std::string::npos) {
            continue;
        }
        indices.insert(name.substr(0, dot));
    }
    return indices.size();
}

}  // namespace

nlohmann::json::json_pointer config_pointer(const ConfigKey& entry) {
    std::string pointer;
    for (const std::string_view name : section_path(entry.section)) {
        pointer += "/" + std::string(name);
    }
    return nlohmann::json::json_pointer(pointer + "/" + entry.key);
}

nlohmann::json config_json(const Config& cfg) {
    // Mirrors the TOML section layout so a manifest diffs directly against a
    // config file rather than needing a key-by-key translation.
    nlohmann::json out = nlohmann::json::object();
    for (const ConfigKey& entry : k_config_keys) {
        nlohmann::json* section = &out;
        for (const std::string_view name : section_path(entry.section)) {
            section = &(*section)[std::string(name)];
        }
        nlohmann::json& slot = (*section)[entry.key];
        std::visit(
            [&](auto member) {
                const auto& field = member.cref(cfg);
                using Field = std::decay_t<decltype(field)>;
                if constexpr (std::is_same_v<Field,
                                             std::chrono::milliseconds>) {
                    slot = field.count();
                } else if constexpr (std::is_enum_v<Field>) {
                    slot = enum_name(field);
                } else {
                    slot = field;
                }
            },
            entry.member);
    }
    return out;
}

namespace {

nlohmann::json tool_calls_json() {
    // `cpu_s` is the children's user and system time, from their rusage:
    // wait4 on an exec, and the fork server's own wait4 relayed with its reply.
    auto row = [](std::size_t calls, std::size_t cache_hits,
                  std::size_t timeouts, double total_s, double cpu_s) {
        return nlohmann::json{{"calls", calls},
                              {"cache_hits", cache_hits},
                              {"timeouts", timeouts},
                              {"total_s", total_s},
                              {"cpu_s", cpu_s}};
    };
    return {
        // `killed` beside `timeouts`: a signal-killed count is scored as
        // unknown, as a timed-out one is.
        {"ltl2tgba",
         [&row] {
             nlohmann::json ltl2tgba =
                 row(Ltl2tgbaStats::n_cache_misses, Ltl2tgbaStats::n_cache_hits,
                     Ltl2tgbaStats::n_timeouts, Ltl2tgbaStats::total_time_s,
                     Ltl2tgbaStats::total_cpu_s);
             ltl2tgba["killed"] = Ltl2tgbaStats::n_killed;
             return ltl2tgba;
         }()},
        // Every ltlfilt exec, over both counted entry points, which is the
        // set total_s is over. Its per-entry-point split is in `caches`.
        {"ltlfilt", row(LtlfiltStats::n_execs(), LtlfiltStats::n_remove_wm_hits,
                        LtlfiltStats::n_timeouts, LtlfiltStats::total_time_s,
                        LtlfiltStats::total_cpu_s)},
        {"ltlsynt", row(RealizabilityChecker::n_cache_misses,
                        RealizabilityChecker::n_cache_hits,
                        RealizabilityChecker::n_timeouts,
                        RealizabilityChecker::total_time_s,
                        RealizabilityChecker::total_cpu_s)},
        // The controller store's ltl2tgba and autfilt execs, apart from the
        // counting path's ltl2tgba row.
        {"controller_check", row(ControllerReuseStats::n_execs,
                                 ControllerReuseStats::n_verdict_hits,
                                 ControllerReuseStats::n_timeouts,
                                 ControllerReuseStats::total_time_s,
                                 ControllerReuseStats::total_cpu_s)},
        // "calls" is black's own exec count: one per `ExpectSat` query SPOT
        // left undecided, and one per model probe.
        {"black", row(SatisfiabilityChecker::n_black_calls,
                      SatisfiabilityChecker::n_cache_hits,
                      SatisfiabilityChecker::n_timeouts,
                      SatisfiabilityChecker::total_time_s,
                      SatisfiabilityChecker::total_cpu_s)},
        // No timeouts field: ganak runs untimed, so it could only ever read 0.
        {"ganak",
         {{"calls", GanakStats::n_cache_misses},
          {"cache_hits", GanakStats::n_cache_hits},
          {"total_s", GanakStats::total_time_s},
          {"cpu_s", GanakStats::total_cpu_s}}},
        // The unrolled trace counter's ganak execs (runtime.trace_counter),
        // apart from the guard counts of the `ganak` row. `cache_hits` are
        // abandonments answered from its memo; an exec killed by a race it
        // lost is in no field.
        {"ganak_unrolled",
         [&row] {
             const std::scoped_lock lock(TraceCounterStats::mutex);
             nlohmann::json ganak_unrolled = row(
                 TraceCounterStats::n_ganak_calls,
                 TraceCounterStats::n_ganak_memo_hits,
                 TraceCounterStats::n_ganak_timeouts,
                 TraceCounterStats::ganak_s, TraceCounterStats::ganak_cpu_s);
             ganak_unrolled["killed"] = TraceCounterStats::n_ganak_killed;
             return ganak_unrolled;
         }()},
        // Every run of the symbolic backend, whatever it answered. It has no
        // memo of its own: the realizability cache sits in front of it.
        {"symgame",
         {{"calls", SymbolicStats::n_runs},
          {"timeouts", SymbolicStats::n_timeouts},
          {"total_s", SymbolicStats::total_time_s},
          {"cpu_s", SymbolicStats::total_cpu_s}}},
        // The status tie-break's measure (fitness.status_tiebreak).
        {"breach", row(BreachStats::n_execs, BreachStats::n_cache_hits,
                       BreachStats::n_timeouts, BreachStats::total_time_s,
                       BreachStats::total_cpu_s)}};
}

nlohmann::json trace_counter_json() {
    const std::scoped_lock lock(TraceCounterStats::mutex);
    return {{"answered",
             {{"dfa", TraceCounterStats::n_dfa_answers},
              {"unrolled", TraceCounterStats::n_unrolled_answers}}},
            {"seconds",
             {{"dfa", TraceCounterStats::dfa_s},
              {"unrolled", TraceCounterStats::unrolled_s}}},
            {"abandoned", TraceCounterStats::n_abandoned},
            {"unparsed", TraceCounterStats::n_unparsed}};
}

// tool_calls split by the mechanism that asked for each call: every
// mechanism, and under it every tool, with its execs, its memo answers and
// its execs' CPU seconds. Summed over the mechanisms, a tool's `calls`,
// `cache_hits` and `cpu_s` equal its tool_calls row.
nlohmann::json solver_calls_json() {
    nlohmann::json out = nlohmann::json::object();
    for (std::size_t mech = 0; mech < k_solver_mechanisms; ++mech) {
        const auto mechanism = static_cast<SolverMechanism>(mech);
        nlohmann::json tools = nlohmann::json::object();
        for (std::size_t idx = 0; idx < k_solver_tools; ++idx) {
            const auto tool = static_cast<SolverTool>(idx);
            tools[solver_tool_name(tool)] = {
                {"calls", SolverCallStats::calls(mechanism, tool)},
                {"cache_hits", SolverCallStats::cache_hits(mechanism, tool)},
                {"cpu_s", SolverCallStats::cpu_s(mechanism, tool)}};
        }
        out[solver_mechanism_name(mechanism)] = std::move(tools);
    }
    return out;
}

// Every memoisation cache in the run, so that a hit rate is derivable for each
// rather than for the four that happened to share a name with a tool. The
// counts are lookups, not execs: several of these sit in front of one tool and
// a miss in one is not a subprocess in another.
// The pairwise implication sweep's own counters. `comparisons` is the
// denominator every other field is read against: `skipped` are the pairs an
// earlier verdict already settled, `duplicates` the specs excluded from the
// sweep outright, and `timeouts` the checks that gave no verdict and so read
// as non-implication. `equivalent_collapsed` counts the pairs found mutually
// equivalent, a class of k members contributing k-1. `fingerprint_refuted`
// counts ordered pairs, two per unordered pair, so a pair both directions of
// which a sampled word refuted never reaches `comparisons` at all.
// `model_words` counts the solver models among those words, summed over the
// tables a streamed sweep draws per batch, and `model_refuted` the ordered
// pairs within `fingerprint_refuted` that only a model word refuted.
// `residual_queries` and `residual_settled` count ordered checks too: those
// that dropped shared guarantees before querying, and those left nothing to
// query. `rule_covered` counts requirements, not checks. `stream_cpu_s` is
// the CPU seconds of the streaming filter's coordinator and of every pool task
// it ran, summed over threads, its solver subprocesses left out; 0 where no
// batch was merged.
nlohmann::json implication_json() {
    return {
        {"comparisons", ImplicationFilterStats::n_comparisons.load()},
        {"skipped", ImplicationFilterStats::n_skipped.load()},
        {"duplicates", ImplicationFilterStats::n_duplicates.load()},
        {"timeouts", ImplicationFilterStats::n_timeouts.load()},
        {"errors", ImplicationFilterStats::n_errors.load()},
        {"equivalent_collapsed",
         ImplicationFilterStats::n_equivalent_collapsed.load()},
        {"fingerprint_refuted",
         ImplicationFilterStats::n_fingerprint_refuted.load()},
        {"model_words", ImplicationFilterStats::n_model_words.load()},
        {"model_refuted", ImplicationFilterStats::n_model_refuted.load()},
        {"residual_queries", ImplicationFilterStats::n_residual_queries.load()},
        {"residual_settled", ImplicationFilterStats::n_residual_settled.load()},
        {"rule_covered", ImplicationFilterStats::n_rule_covered.load()},
        {"stream_cpu_s",
         static_cast<double>(ImplicationFilterStats::n_stream_cpu_ns.load()) /
             1e9}};
}

nlohmann::json caches_json() {
    auto row = [](std::size_t hits, std::size_t misses) {
        return nlohmann::json{{"hits", hits}, {"misses", misses}};
    };
    return {
        {"fitness",
         row(FitnessCacheStats::n_hits, FitnessCacheStats::n_misses)},
        {"satisfiability", row(SatisfiabilityChecker::n_cache_hits,
                               SatisfiabilityChecker::n_cache_misses)},
        {"realizability",
         nlohmann::json{
             {"hits", RealizabilityChecker::n_cache_hits},
             {"misses", RealizabilityChecker::n_cache_misses},
             // Answered from the monotone subsumption table rather
             // than by an exec. Not a hit: a hit is the same
             // question asked twice.
             {"subsumed", RealizabilityChecker::n_subsumed},
             {"rule_subsumed", RealizabilityChecker::n_rule_subsumed},
             // Decided by satisfiability, the query having no inputs.
             {"satisfiability_routed",
              RealizabilityChecker::n_satisfiability_routed},
             // Answered realizable by a controller ltlsynt emitted for
             // another query; disjoint from the counts above.
             // The symbolic backend (`runtime.realizability_backend`).
             // Outside shadow mode a decided query reaches none of the counts
             // above or below; in shadow mode every agreement is also
             // counted where the rest of the checker decided it.
             {"symbolic",
              {{"decided", SymbolicStats::n_decided},
               {"declined", SymbolicStats::n_declined},
               {"screened", SymbolicStats::n_screened},
               {"cached_declines", SymbolicStats::n_cached_declines},
               {"timed_out", SymbolicStats::n_timeouts},
               {"errors", SymbolicStats::n_errors},
               {"shadow_agreements", SymbolicStats::n_shadow_agreements},
               {"total_s", SymbolicStats::total_time_s},
               {"total_cpu_s", SymbolicStats::total_cpu_s},
               // Escalate backend: queries put to symgame after ltlsynt's
               // short attempt, those it decided, and whether (and after how
               // many) escalation stopped for the rest of the run.
               {"escalations", SymbolicStats::n_escalations},
               {"escalations_decided", SymbolicStats::n_escalations_decided},
               {"escalation_stopped", SymbolicStats::escalation_stopped},
               {"escalations_at_stop", SymbolicStats::n_escalations_at_stop}}},
             {"controller_reuse",
              {{"attempts", ControllerReuseStats::n_attempts},
               {"hits", ControllerReuseStats::n_hits},
               {"guarantees_checked",
                ControllerReuseStats::n_guarantees_checked},
               {"verdicts_recalled", ControllerReuseStats::n_verdict_hits},
               {"stored", ControllerReuseStats::n_stored},
               // Turned away by the screen-time gate.
               {"gated", ControllerReuseStats::n_gated}}},
             // The execs (misses) split by outcome, with the speculative
             // ones and the slow decided ones counted again within them.
             {"execs",
              {{"realizable", RealizabilityChecker::n_exec_realizable},
               {"unrealizable", RealizabilityChecker::n_exec_unrealizable},
               {"timed_out", RealizabilityChecker::n_timeouts},
               {"capability_errors", RealizabilityChecker::n_capability_errors},
               {"speculative", RealizabilityChecker::n_speculative_execs},
               // Queries asked again without decomposition, a second exec
               // each, and those the second exec decided.
               {"decompose_reasks", RealizabilityChecker::n_decompose_reasks},
               {"reasks_decided", RealizabilityChecker::n_reasks_decided},
               {"decided_over_1s", RealizabilityChecker::n_decided_over_1s},
               {"decided_over_2s", RealizabilityChecker::n_decided_over_2s},
               {"decided_over_5s", RealizabilityChecker::n_decided_over_5s},
               {"slowest_decided_s",
                RealizabilityChecker::slowest_decided_s}}}}},
        {"count_traces",
         row(CountTracesStats::n_hits, CountTracesStats::n_misses)},
        {"ltl2tgba",
         row(Ltl2tgbaStats::n_cache_hits, Ltl2tgbaStats::n_cache_misses)},
        {"ganak", row(GanakStats::n_cache_hits, GanakStats::n_cache_misses)},
        {"remove_wm",
         row(LtlfiltStats::n_remove_wm_hits, LtlfiltStats::n_remove_wm_execs)},
        // Memoised nowhere: check_satisfiability caches the decided answer one
        // layer up, so a repeat never reaches it. Reported with no hits rather
        // than omitted, so that a reader summing execs finds it.
        {"spot_satisfiable", row(0, LtlfiltStats::n_satisfiable_execs)}};
}

// The external tools as this process resolved them. Two hosts at one commit
// can run different solvers, and an environment override can swap one in
// without a rebuild, so `commit` alone does not say what gave the verdicts.
// Spot's `path` is its bin directory, since every Spot tool is read from it.
// The formaliser is absent: it is a test oracle, and no binary runs it.
nlohmann::json external_tools_json() {
    auto row = [](const ToolPath& path, const ToolVersion& version) {
        return nlohmann::json{
            {"path", path.m_path},
            {"from_env", path.m_from_env},
            {"version", version.m_version ? nlohmann::json(*version.m_version)
                                          : nlohmann::json(nullptr)},
            {"version_error", version.m_error.empty()
                                  ? nlohmann::json(nullptr)
                                  : nlohmann::json(version.m_error)}};
    };
    // A server answers with the code of the solver it was linked from, which
    // the build ties to the `spot` or `black` row's version; `active` says
    // whether the run's calls went through it. For Spot that decides whether
    // its controllers can be compared byte for byte with an exec run's.
    auto server_row = [](const ToolPath& server, ToolServerSlot slot) {
        return nlohmann::json{
            {"path", server.m_path.empty() ? nlohmann::json(nullptr)
                                           : nlohmann::json(server.m_path)},
            {"from_env", server.m_from_env},
            {"active", tool_server_active(slot)}};
    };
    return {{"spot", row(spot_bin_dir_source(), spot_version())},
            {"spot_server",
             server_row(spot_server_path_source(), ToolServerSlot::Spot)},
            // No version probe: symgame is built from this tree against the
            // Spot the `spot` row names.
            {"symgame",
             {{"path", symgame_path_source().m_path},
              {"from_env", symgame_path_source().m_from_env}}},
            // Built as symgame is, so it has no version probe either.
            {"breach",
             {{"path", breach_path_source().m_path},
              {"from_env", breach_path_source().m_from_env}}},
            {"ganak", row(ganak_path_source(), ganak_version())},
            {"black", row(black_path_source(), black_version())},
            {"black_server",
             server_row(black_server_path_source(), ToolServerSlot::Black)}};
}

nlohmann::json tool_server_stats_json(ToolServerSlot slot) {
    const ToolServerStats& stats = tool_server_stats(slot);
    return {{"started", stats.n_started.load()},
            {"requests", stats.n_requests.load()},
            {"killed", stats.n_killed.load()},
            {"discarded", stats.n_discarded.load()},
            {"failures", stats.n_failures.load()}};
}

nlohmann::json fitness_cache_json() {
    return {{"hits", FitnessCacheStats::n_hits},
            {"misses", FitnessCacheStats::n_misses}};
}

nlohmann::json order_crossover_json() {
    constexpr std::array<const char*, k_order_crossover_kinds> k_names = {
        "join", "meet", "relink"};
    nlohmann::json counts = nlohmann::json::object();
    for (std::size_t kind = 0; kind < k_order_crossover_kinds; ++kind) {
        counts[k_names[kind]] = {
            {"attempted", OrderCrossoverStats::n_attempted[kind].load()},
            {"proved", OrderCrossoverStats::n_proved[kind].load()},
            {"realizable", OrderCrossoverStats::n_realizable[kind].load()}};
    }
    return counts;
}

}  // namespace

std::vector<std::string> ignored_non_default_keys(const Config& cfg,
                                                  RepairInput input) {
    // Compared through config_json() so that each key is read by the same code
    // that records it, and a key added to one table cannot drift from the
    // other.
    const nlohmann::json actual = config_json(cfg);
    const nlohmann::json defaults = config_json(Config{});
    std::vector<std::string> ignored;
    for (const ConfigKey& entry : k_config_keys) {
        if (unread_on(entry, input) && actual.at(config_pointer(entry)) !=
                                           defaults.at(config_pointer(entry))) {
            ignored.push_back(std::string(entry.section) + "." + entry.key);
        }
    }
    return ignored;
}

std::string key_reader_name(const std::string& key) {
    for (const ConfigKey& entry : k_config_keys) {
        if (std::string(entry.section) + "." + entry.key != key) {
            continue;
        }
        switch (entry.reader) {
            case KeyReader::Both:
                return "";
            case KeyReader::Fretish:
                return "FRETISH";
            case KeyReader::Tlsf:
                return "TLSF";
            case KeyReader::Psp:
                return "PSP";
            case KeyReader::Ordered:
                return "FRETISH and PSP";
        }
    }
    return "";
}

namespace {

// The manifest of a run that ended as @p end says, @p budget null where a
// killed run was stopped before its search began. A killed run's manifest is
// built on the watchdog thread while the search's threads still run, so it
// reads nothing that the end of the search writes (the repairs, the final
// front, the output tail's timings) and nothing that is not a plain counter or
// guarded by its own lock (the input screen's strings), and reports each of
// those as null.
nlohmann::json manifest_json(const std::filesystem::path& dir,
                             const std::string& input_path, std::size_t seed,
                             const Config& cfg, const SearchBudget* budget,
                             RepairInput input, RunEnd end) {
    const bool killed = end == RunEnd::Killed;
    const nlohmann::json null_json(nullptr);
    nlohmann::json stopped_by = "killed";
    if (!killed) {
        stopped_by = enum_name(stop_reason(*budget));
    }
    nlohmann::json individuals_bred = null_json;
    if (budget != nullptr && budget->active()) {
        individuals_bred = budget->bred();
    }
    nlohmann::json config = config_json(cfg);
    for (const ConfigKey& entry : k_config_keys) {
        if (unread_on(entry, input)) {
            config[config_pointer(entry)] = nullptr;
        }
    }
    nlohmann::json manifest{
        {"schema_version", k_schema_version},
        {"tool", "peredur"},
        {"commit", version::commit()},
        {"commit_short", version::commit_short()},
        {"dirty", version::dirty()},
        {"external_tools", external_tools_json()},
        {"finished_utc", utc_timestamp()},
        {"wall_s",
         budget != nullptr ? nlohmann::json(budget->elapsed_s()) : null_json},
        // Of wall_s, the seconds the post-search tail took: the output gate on
        // the final population, the climb, the final filters and the rescore.
        // Machine-dependent, as wall_s is.
        {"finish_wall_s",
         killed ? null_json : nlohmann::json(OutputTailStats::wall_s)},
        // finish_wall_s's waits for the implication filter, before the
        // climb and after it ("Output climb" in docs/dev/operators.md).
        {"finish_wait_pre_climb_s",
         killed ? null_json
                : nlohmann::json(OutputTailStats::wait_pre_climb_s)},
        {"finish_wait_post_climb_s",
         killed ? null_json
                : nlohmann::json(OutputTailStats::wait_post_climb_s)},
        // Which budget ended the run, the generations it completed, and the
        // offspring it bred getting there. individuals_bred is null under the
        // default configuration: counting an offspring means comparing it
        // against the parent it was bred from, which an unbudgeted run does not
        // pay for, so a zero here would read as a fact rather than as an
        // absence.
        // A run SIGTERM stopped reads "killed" (src/repair/termination.hpp).
        {"stopped_by", std::move(stopped_by)},
        {"generations_run", budget != nullptr ? budget->generations() : 0},
        {"individuals_bred", std::move(individuals_bred)},
        // What deadline_mode = "finish" did; null under "generation" and
        // in a killed run's manifest.
        {"deadline", killed ? null_json : deadline_json(cfg)},
        {"input", input_path},
        {"seed", seed},
        {"n_repairs", killed ? null_json : nlohmann::json(count_repairs(dir))},
        // Null when the input passed every check, which is the ordinary case;
        // the name of the check it failed otherwise.
        {"input_screen", killed || InputScreen::failed_check.empty()
                             ? null_json
                             : nlohmann::json(InputScreen::failed_check)},
        // Null unless a tool raised while screening, in which case
        // `input_screen` above is null for want of a verdict rather than
        // because the input passed. A campaign partitioning on `input_screen`
        // must read this key too, or it counts an unscreened run as a clean
        // one.
        {"input_screen_error", killed || InputScreen::error.empty()
                                   ? null_json
                                   : nlohmann::json(InputScreen::error)},
        // Null when no screen ran, which is the case under an unlimited
        // budget. `decided` false means the budget could not settle the input
        // specification's own realizability, so a campaign can partition its
        // zero-yield rows on the budget rather than read them as search
        // failures. `observed_ms` is a lower bound when undecided: the child
        // was killed at the budget.
        {"budget_screen",
         BudgetScreen::observed_ms < 0
             ? nlohmann::json(nullptr)
             : nlohmann::json({{"ltlsynt_ms", BudgetScreen::observed_ms},
                               {"decided", BudgetScreen::decided}})},
        {"config", std::move(config)},
        {"tool_calls", tool_calls_json()},
        {"solver_calls", solver_calls_json()},
        // Which engine answered each trace count, and the wall seconds spent
        // in each (runtime.trace_counter). A race's losing side is charged up
        // to its kill. `abandoned` counts left unknown, `unparsed` formulae
        // the unrolling could not read and the DFA counted.
        {"trace_counter", trace_counter_json()},
        // All zero unless runtime.spot_server, or runtime.black_server, is
        // on. A failure is a call that fell back to an exec. At a timeout or
        // cancellation, `killed` counts tools killed (or solves interrupted)
        // by a server that was kept, and `discarded` servers killed with
        // their tool.
        {"spot_server", tool_server_stats_json(ToolServerSlot::Spot)},
        {"black_server", tool_server_stats_json(ToolServerSlot::Black)},
        {"n_constant_folded", SatisfiabilityChecker::n_constant_folded.load()},
        {"n_spot_decided", SatisfiabilityChecker::n_spot_decided.load()},
        {"n_escalations_declined",
         SatisfiabilityChecker::n_escalations_declined.load()},
        {"n_model_probe_sat", SatisfiabilityChecker::n_model_probe_sat.load()},
        {"n_weak_operator_unresolved",
         SatisfiabilityChecker::n_weak_operator_unresolved.load()},
        {"n_tautology_substitutions", Ltl2tgbaStats::n_tautology_substitutions},
        {"mrs_screen",
         {{"screened", MrsScreenStats::n_screened.load()},
          {"unsatisfiable", MrsScreenStats::n_unsatisfiable.load()},
          {"undecided", MrsScreenStats::n_undecided.load()}}},
        {"mrs_speculation",
         {{"issued", MrsSpeculationStats::n_issued.load()},
          {"started", MrsSpeculationStats::n_started.load()},
          {"consumed", MrsSpeculationStats::n_consumed.load()},
          {"killed", MrsSpeculationStats::n_killed.load()}}},
        // Zero on every count unless genetic.p_order_crossover is above 0;
        // TLSF runs never take the arm.
        {"order_crossover", order_crossover_json()},
        // Distinct accumulated repairs the final population's gated collection
        // did not hold. They are candidates for the output, which keeps the
        // maximal ones.
        {"n_accumulated_repairs",
         killed ? null_json : nlohmann::json(AccumulatorStats::n_contributed)},
        // Rewrites whose slot blame_targeted_slots drew from a narrowed list.
        // Zero whenever the key is off.
        {"n_targeted_mutations", SlotTargetingStats::n_targeted.load()},
        // Every FRETISH and PSP mutation, and those that reached the slot draw,
        // which their n_targeted_mutations is a subset of. Zero on the TLSF
        // path, which counts n_targeted_mutations alone.
        {"n_mutations", MutationStats::n_mutations.load()},
        {"n_slot_draws", MutationStats::n_slot_draws.load()},
        // Candidates maximality demotion moved one front down at survivor
        // selection, over every generation. Zero wherever the key is off.
        {"n_maximality_demotions", DemotionStats::n_demoted},
        // Candidates maximality_removal erased from the survivor pool instead
        // of demoting, over every generation. Zero wherever the key is off.
        {"n_maximality_removals", DemotionStats::n_removed},
        // Selections where removal would have emptied the pool and demoted
        // instead. Zero wherever the key is off.
        {"n_maximality_removal_fallbacks", DemotionStats::n_removal_fallbacks},
        // Every Nsga2Apportion survivor selection, and those whose distinct
        // pool (after any removal) was truncated to population_size or
        // replicated up to it; pool_size_sum / selections is the mean distinct
        // pool. Counted whether or not demotion is on; zero under the other
        // schemes.
        {"survivor_selection",
         {{"selections", SurvivorSelectionStats::n_selections.load()},
          {"truncated", SurvivorSelectionStats::n_truncated.load()},
          {"replicated", SurvivorSelectionStats::n_replicated.load()},
          {"pool_size_sum", SurvivorSelectionStats::pool_size_sum.load()}}},
        // The final population's first front by objectives alone, and its
        // realizable members another realizable member is proved strictly
        // stronger than. Measured whether or not demotion is on; null without
        // a status objective and on the TLSF path.
        {"final_front",
         !killed && DemotionStats::final_front.has_value()
             ? nlohmann::json(
                   {{"members", DemotionStats::final_front->n_members},
                    {"realizable", DemotionStats::final_front->n_realizable},
                    {"gutted", DemotionStats::final_front->n_gutted}})
             : nlohmann::json(nullptr)},
        // What genetic.crowding = "specification" did: sorts crowded by
        // farthest-point order, survivor selections that cut a front, and the
        // specification distances computed. Zero whenever the key is
        // "objective".
        {"specification_crowding",
         {{"sorts", SpecificationCrowdingStats::n_sorts.load()},
          {"cut_fronts", SpecificationCrowdingStats::n_cut_fronts.load()},
          {"distances", SpecificationCrowdingStats::n_distances.load()}}},
        // What genetic.novelty did: novelty values read at a sort, rule
        // checks of an accumulated repair against a candidate and those
        // proved, and evaluations of a realizable candidate some repair
        // implied. Zero whenever the key is off.
        {"novelty",
         {{"evaluations", NoveltyStats::n_evaluations.load()},
          {"checks", NoveltyStats::n_checks.load()},
          {"implied", NoveltyStats::n_implied.load()},
          {"covered", NoveltyStats::n_covered.load()}}},
        // What genetic.novelty_tiebreak did: sorts ordered by the novelty
        // count within each front, the values read there, the sorts whose
        // order and the survivor selections whose kept set differ from
        // crowding alone. Zero whenever the key is off.
        {"novelty_tiebreak",
         {{"sorts", NoveltyTiebreakStats::n_sorts.load()},
          {"evaluations", NoveltyTiebreakStats::n_evaluations.load()},
          {"reordered", NoveltyTiebreakStats::n_reordered.load()},
          {"survivors_changed",
           NoveltyTiebreakStats::n_survivors_changed.load()}}},
        // What fitness.status_tiebreak = "breach" did: the sorts it was asked
        // for, the candidates tied on a status between 0 and 1 and the
        // distinct queries they made, summed over those sorts, and the tied
        // candidates it left unseparated. `conjuncts` and `conjunct_hits` are
        // the lookups of a conjunct's automaton and those that held it, and
        // `fallbacks` the queries answered from the whole formulas. Zero
        // whenever the key is "none".
        {"status_tiebreak",
         {{"sorts", BreachTiebreakStats::n_sorts.load()},
          {"tied", BreachTiebreakStats::n_tied.load()},
          {"queries", BreachTiebreakStats::n_queries.load()},
          {"undecided", BreachTiebreakStats::n_undecided.load()},
          {"realizable", BreachTiebreakStats::n_realizable.load()},
          {"errors", BreachStats::n_errors},
          {"conjuncts", BreachStats::n_conjuncts},
          {"conjunct_hits", BreachStats::n_conjunct_hits},
          {"fallbacks", BreachStats::n_fallbacks}}},
        // What mutation.slot_coverage did: slot draws made with coverage
        // counts, and those whose unequal weights replaced the uniform draw.
        // Zero whenever the key is off.
        {"slot_coverage",
         {{"draws", SlotCoverageStats::n_draws.load()},
          {"weighted", SlotCoverageStats::n_weighted.load()}}},
        // What genetic.spread_init did to the seed population: the slots the
        // weakenings were spread over, the seeds proved weaker than the
        // original, and those left as the original. Zero whenever the key is
        // off.
        {"spread_init",
         {{"targets", SpreadInitStats::n_targets},
          {"seeded", SpreadInitStats::n_seeded},
          {"failed", SpreadInitStats::n_failed}}},
        // What mutation.flip_tabu and flip_sideways did: realizability flips
        // recorded against a lineage's slots, slots gone tabu, slot draws that
        // skipped a tabu slot or kept the full list for want of another, and
        // sideways rewrites of a flipped slot and those kept. Zero whenever
        // flip_tabu is 0.
        {"flip_lineage",
         {{"flips", FlipLineageStats::n_flips.load()},
          {"tabu", FlipLineageStats::n_tabu.load()},
          {"skipped", FlipLineageStats::n_skipped.load()},
          {"fallbacks", FlipLineageStats::n_fallbacks.load()},
          {"sideways", FlipLineageStats::n_sideways.load()},
          {"sideways_kept", FlipLineageStats::n_sideways_kept.load()}}},
        // The output climb, all zero unless filters.climb_output is on.
        {"climb",
         {{"climbed", ClimbStats::n_climbed.load()},
          {"steps_tried", ClimbStats::n_steps_tried.load()},
          {"steps_accepted", ClimbStats::n_steps_accepted.load()},
          {"queries", ClimbStats::n_queries.load()},
          {"ltlsynt_execs", ClimbStats::n_ltlsynt_execs.load()},
          {"memo_hits", ClimbStats::n_memo_hits.load()},
          {"subsumed", ClimbStats::n_subsumed.load()},
          {"rule_subsumed", ClimbStats::n_rule_subsumed.load()},
          {"satisfiability_routed", ClimbStats::n_satisfiability_routed.load()},
          {"controller_hits", ClimbStats::n_controller_hits.load()},
          {"gate_errors", ClimbStats::n_gate_errors.load()},
          {"wall_s", ClimbStats::wall_s},
          {"by_step", climb_by_step()}}},
        // What direction_gated did: free rewrites returned as the parent for
        // moving the forbidden way, and steps a realizable parent took back
        // towards the original. Zero whenever the key is off.
        {"direction_gate",
         {{"forbidden", DirectionGateStats::n_forbidden.load()},
          {"steps", DirectionGateStats::n_steps.load()},
          {"bisected", DirectionGateStats::n_bisected.load()},
          {"steps_realizable", DirectionGateStats::n_steps_realizable.load()}}},
        // What step_scaling did: mutations run under a scale, and the large
        // moves and single tick-count edges they took, zero whenever the key
        // is off. The unscaled counts are the same three for the mutations a
        // scale would have applied to with the key at 0, zero whenever it is
        // on.
        {"step_scaling",
         {{"scaled", StepScalingStats::n_scaled.load()},
          {"large", StepScalingStats::n_large.load()},
          {"small", StepScalingStats::n_small.load()},
          {"unscaled", StepScalingStats::n_unscaled.load()},
          {"unscaled_large", StepScalingStats::n_unscaled_large.load()},
          {"unscaled_small", StepScalingStats::n_unscaled_small.load()}}},
        // What the PSP arms did: moves of the pattern, the scope and the count
        // along their orders, formula fields filled by donation after such a
        // move, monotone and free formula rewrites, crossovers that changed
        // the first parent, and repairs written with a gutted guarantee. Zero
        // on the other paths.
        {"psp",
         {{"pattern_moves", psp::PspMoveStats::n_pattern.load()},
          {"scope_moves", psp::PspMoveStats::n_scope.load()},
          {"count_moves", psp::PspMoveStats::n_count.load()},
          {"donated_fields", psp::PspMoveStats::n_donated.load()},
          {"monotone_rewrites", psp::PspMoveStats::n_monotone.load()},
          {"free_rewrites", psp::PspMoveStats::n_free.load()},
          {"crossovers", psp::PspMoveStats::n_crossovers.load()},
          {"gutted_repairs", psp::GuttingStats::n_gutted_repairs}}},
        // What the parent-verdict stage did: offspring dropped as proved
        // strengthenings of a parent the realizability memo showed
        // unrealizable, and proved strengthenings kept because the parent's
        // verdict was undecided. Zero whenever the key is off.
        // Candidates the assumption-vacuity check rejected, per generation
        // and at the gate. Zero whenever filters.assumption_vacuity is off.
        {"assumption_vacuity",
         {{"rejected", AssumptionVacuityStats::n_rejected.load()}}},
        {"parent_verdict",
         {{"dropped", ParentVerdictStats::n_dropped.load()},
          {"unproved", ParentVerdictStats::n_unproved.load()}}},
        // ltlsynt calls that reported SPOT's acceptance-set ceiling rather than
        // a verdict, resolved as undecided rather than ending the run.
        {"n_ltlsynt_capability_errors",
         RealizabilityChecker::n_capability_errors},
        // Well-separation queries that raised instead of answering, resolved as
        // undecided (the candidate is dropped) rather than propagating.
        {"n_well_separation_errors", WellSeparationStats::n_errors.load()},
        // Candidates a per-generation filter rejected because its check
        // raised, within the budget make_predicate_filter allows.
        {"n_filter_errors", FilterErrorStats::n_rejected},
        {"fitness_cache", fitness_cache_json()},
        {"caches", caches_json()},
        {"implication", implication_json()}};
    return manifest;
}

// Writes @p manifest beside a temporary name and renames it into place, so a
// reader never sees half a manifest, whichever thread is writing it.
void write_manifest_file(const std::filesystem::path& dir,
                         const nlohmann::json& manifest) {
    const std::filesystem::path path = dir / k_run_manifest_name;
    std::filesystem::path partial = path;
    partial += ".partial";
    {
        std::ofstream out(partial);
        if (!out) {
            std::cerr << "warning: could not write " << path.string()
                      << "; the run's repairs are unaffected\n";
            return;
        }
        out << manifest.dump(2) << "\n";
    }
    std::error_code error;
    std::filesystem::rename(partial, path, error);
    if (error) {
        std::cerr << "warning: could not write " << path.string() << " ("
                  << error.message() << "); the run's repairs are unaffected\n";
    }
}

}  // namespace

void write_run_manifest(const std::string& output_dir,
                        const std::string& input_path, std::size_t seed,
                        const Config& cfg, const SearchBudget& budget,
                        RepairInput input) {
    const std::filesystem::path dir(output_dir);
    write_manifest_file(dir, manifest_json(dir, input_path, seed, cfg, &budget,
                                           input, RunEnd::Finished));
}

void write_killed_manifest(const std::string& output_dir,
                           const std::string& input_path, std::size_t seed,
                           const Config& cfg, const SearchBudget* budget,
                           RepairInput input) {
    const std::filesystem::path dir(output_dir);
    write_manifest_file(dir, manifest_json(dir, input_path, seed, cfg, budget,
                                           input, RunEnd::Killed));
}
