#include "runner/breach.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "runner/formula_input.hpp"
#include "runner/process.hpp"
#include "runner/spot_internal.hpp"
#include "runner/tool_paths.hpp"
#include "runner/tool_stats.hpp"
#include "solver_calls.hpp"

namespace {

// Set once at startup and read by every worker, hence atomic. Mirrors
// RuntimeConfig::breach_timeout.
std::atomic<std::int64_t> g_breach_timeout_ms{2'000};

// Guards the memo and BreachStats. No exec runs under it.
std::mutex g_breach_mutex;

std::unordered_map<std::string, std::optional<BreachResult>>& memo() {
    static std::unordered_map<std::string, std::optional<BreachResult>> answers;
    return answers;
}

// Each conjunct's automaton, as `breach --part` prints it, under the
// conjunct's canonical form; nullopt where the tool gave none. An automaton
// names its atoms, so the key keeps the names.
std::unordered_map<std::string, std::optional<std::string>>& automata() {
    static std::unordered_map<std::string, std::optional<std::string>> held;
    return held;
}

// Runs the tool and counts the run.
ProcessResult run_tool(std::vector<std::string> options,
                       const std::string& input) {
    options.insert(options.begin(), breach_path());
    ProcessResult result;
    try {
        result = execute_and_capture_with_input(
            options, input,
            std::chrono::milliseconds(g_breach_timeout_ms.load()));
    } catch (const std::exception&) {
        // A tool that could not be started answers nothing. The tie-break is
        // advisory, so the run goes on and n_errors says why it did nothing.
        result.m_exit_code = -1;
    }
    const std::scoped_lock lock(g_breach_mutex);
    BreachStats::n_execs++;
    SolverCallStats::record_call(SolverTool::Breach);
    record_exec<BreachStats>(result, SolverTool::Breach);
    return result;
}

std::optional<BreachResult> read_answer(const ProcessResult& result) {
    if (result.m_timed_out || result.m_exit_code != 0) {
        return std::nullopt;
    }
    std::istringstream answer(result.m_output);
    std::string verdict;
    double play = 0.0;
    if (!(answer >> verdict >> play) || !std::isfinite(play) || play < 0.0 ||
        play > 1.0 || (verdict != "REALIZABLE" && verdict != "UNREALIZABLE")) {
        return std::nullopt;
    }
    return BreachResult{verdict == "REALIZABLE", play};
}

// The automaton of @p ltl on one line, from the memo or the tool. Two threads
// that miss together both run the tool, and get the same text.
std::optional<std::string> automaton_of(const std::string& ltl) {
    const std::string& key = formula_key::canonical(ltl);
    {
        const std::scoped_lock lock(g_breach_mutex);
        BreachStats::n_conjuncts++;
        const auto found = automata().find(key);
        if (found != automata().end()) {
            BreachStats::n_conjunct_hits++;
            return found->second;
        }
    }
    ProcessResult result = run_tool({"--part"}, spot_formula_line(key));
    std::optional<std::string> automaton;
    if (!result.m_timed_out && result.m_exit_code == 0 &&
        result.m_output.rfind("HOA:", 0) == 0) {
        automaton = std::move(result.m_output);
    }
    const std::scoped_lock lock(g_breach_mutex);
    return automata().emplace(key, std::move(automaton)).first->second;
}

std::string names_of(const BreachQuery& query) {
    return spot_internal::join_comma(query.m_inputs) + "\n" +
           spot_internal::join_comma(query.m_outputs) + "\n";
}

// The query as `breach --parts` reads it, or nullopt where a conjunct has no
// automaton.
std::optional<std::string> assembled_input(const BreachQuery& query) {
    std::string input = names_of(query);
    for (const BreachConjunct& conjunct : query.m_conjuncts) {
        const std::optional<std::string> automaton =
            automaton_of(conjunct.m_ltl);
        if (!automaton.has_value()) {
            return std::nullopt;
        }
        input += conjunct.m_roles + " " + *automaton;
    }
    return input;
}

// Asks the tool. A timeout over the conjuncts' automata is the answer, since
// translating the formulas whole takes longer still; any other failure there
// falls back to the whole formulas.
ProcessResult ask(const BreachQuery& query) {
    const std::string depth = std::to_string(k_breach_depth);
    if (!query.m_conjuncts.empty()) {
        if (const std::optional<std::string> input = assembled_input(query)) {
            ProcessResult result =
                run_tool({"--parts", "--depth", depth}, *input);
            if (result.m_timed_out || read_answer(result).has_value()) {
                return result;
            }
        }
        const std::scoped_lock lock(g_breach_mutex);
        BreachStats::n_fallbacks++;
    }
    return run_tool({"--depth", depth},
                    names_of(query) + spot_formula_line(query.m_formula) +
                        spot_formula_line(query.m_guarantees));
}

}  // namespace

const ToolPath& breach_path_source() {
#ifdef BREACH_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_BREACH_PATH", BREACH_PATH);
#else
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_BREACH_PATH", "");
#endif
    return k_path;
}

std::string breach_path() { return breach_path_source().m_path; }

void set_breach_timeout(std::chrono::milliseconds timeout) {
    g_breach_timeout_ms.store(timeout.count());
}

// The answer depends on the pair of formulas, so the key is of one formula
// that holds both. U keeps its operands' order, and canonicalisation
// simplifies nothing away.
std::string breach_key(const BreachQuery& query) {
    return formula_key::realizability(
               "(" + query.m_formula + ") U (" + query.m_guarantees + ")",
               query.m_inputs, query.m_outputs) +
           (query.m_conjuncts.empty() ? " whole" : "");
}

std::optional<BreachResult> run_breach(const BreachQuery& query) {
    const std::string key = breach_key(query);
    {
        const std::scoped_lock lock(g_breach_mutex);
        const auto found = memo().find(key);
        if (found != memo().end()) {
            BreachStats::n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Breach);
            return found->second;
        }
    }
    const ProcessResult result = ask(query);
    const std::optional<BreachResult> answer = read_answer(result);
    const std::scoped_lock lock(g_breach_mutex);
    if (!answer.has_value() && !result.m_timed_out) {
        BreachStats::n_errors++;
    }
    memo().emplace(key, answer);
    return answer;
}
