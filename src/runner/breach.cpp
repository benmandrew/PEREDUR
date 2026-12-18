#include "runner/breach.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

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
        query.m_inputs, query.m_outputs);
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
    ProcessResult result;
    try {
        result = execute_and_capture_with_input(
            {breach_path(), "--depth", std::to_string(k_breach_depth)},
            spot_internal::join_comma(query.m_inputs) + "\n" +
                spot_internal::join_comma(query.m_outputs) + "\n" +
                spot_formula_line(query.m_formula) +
                spot_formula_line(query.m_guarantees),
            std::chrono::milliseconds(g_breach_timeout_ms.load()));
    } catch (const std::exception&) {
        // A tool that could not be started answers nothing. The tie-break is
        // advisory, so the run goes on and n_errors says why it did nothing.
        result.m_exit_code = -1;
    }
    const std::optional<BreachResult> answer = read_answer(result);
    const std::scoped_lock lock(g_breach_mutex);
    BreachStats::n_execs++;
    SolverCallStats::record_call(SolverTool::Breach);
    record_exec<BreachStats>(result, SolverTool::Breach);
    if (!answer.has_value() && !result.m_timed_out) {
        BreachStats::n_errors++;
    }
    memo().emplace(key, answer);
    return answer;
}
