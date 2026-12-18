#include "runner/spot.hpp"

#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/breach.hpp"
#include "runner/formula_input.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/spot_internal.hpp"
#include "runner/symbolic.hpp"
#include "runner/tool_stats.hpp"
#include "solver_calls.hpp"
#include "tool_paths.hpp"

using spot_internal::controller_reuse_available;
using spot_internal::fretish_sides_of;
using spot_internal::is_tautology_print_error;
using spot_internal::k_universal_hoa;
using spot_internal::query_scope;
using spot_internal::signature_of;

namespace {

// Per-call wall-clock budget for the ltlsynt exec, in milliseconds; 0 disables
// the timeout. Set once at startup from RuntimeConfig::ltlsynt_timeout, read by
// every worker, hence atomic. ltlsynt normally decides in milliseconds, but
// hard synthesis queries the genetic search stumbles onto can run for minutes
// with no upper bound, so an unbounded run stalls on the tail.
std::atomic<std::int64_t> g_ltlsynt_timeout_ms{0};

// How long the decomposed attempt may run before the query is re-asked without
// decomposition, in milliseconds; 0 makes one attempt. Set once at startup
// from RuntimeConfig::ltlsynt_decompose_budget.
std::atomic<std::int64_t> g_ltlsynt_decompose_budget_ms{0};

// Per-call wall-clock budget for the ltl2tgba counting exec, in milliseconds; 0
// disables the timeout. Set once at startup from
// RuntimeConfig::ltl2tgba_timeout, read by every scoring worker, hence atomic.
// Mirrors g_ltlsynt_timeout_ms: ltl2tgba has no internal timeout and its -D
// determinization can run unbounded on the deeply nested formulae the search
// builds, orphaning a multi-GB process when the run is torn down.
std::atomic<std::int64_t> g_ltl2tgba_timeout_ms{0};

// runtime.realizability_backend and runtime.symbolic_timeout_ms, set once at
// startup and read by every worker.
std::atomic<bool> g_symbolic_enabled{false};
std::atomic<bool> g_symbolic_shadow{false};
std::atomic<std::int64_t> g_symbolic_timeout_ms{10'000};
// runtime.realizability_backend = "escalate": ltlsynt first, and a query still
// running after g_escalate_after_ms is put to symgame for g_escalate_budget_ms.
std::atomic<bool> g_symbolic_escalate{false};
std::atomic<std::int64_t> g_escalate_after_ms{250};
std::atomic<std::int64_t> g_escalate_budget_ms{2'000};

// Escalation stops for the rest of the run once k_escalation_trial escalations
// have been made and symgame decided fewer than 1 in
// k_escalation_min_decided_ratio of them. On a family symgame cannot play (it
// declines every query, or times out on every one) each escalation costs its
// budget and then the whole ltlsynt query as well.
constexpr std::size_t k_escalation_trial = 8;
constexpr std::size_t k_escalation_min_decided_ratio = 4;

}  // namespace

namespace spot_internal {

std::string join_comma(const std::vector<std::string>& items) {
    std::string result;
    bool first = true;
    for (const auto& item : items) {
        if (!first) {
            result += ',';
        }
        result += item;
        first = false;
    }
    return result;
}

// SPOT 2.15.1 and 2.16.1's ltl2tgba abort with exit 2 and this stderr line
// when a formula reduces to a tautology (the printed automaton is universal,
// hence complete, but its prop_complete() flag was left unset). 2.16.3 prints
// the automaton instead; the match stays for a PEREDUR_SPOT_BIN_DIR naming an
// older SPOT.
// The signature is stable across the invocation's binary-path prefix.
bool is_tautology_print_error(const ProcessResult& result) {
    return result.m_exit_code == 2 &&
           result.m_output.find("automaton is complete but prop_complete()") !=
               std::string::npos;
}

std::int64_t ltlsynt_timeout_ms() { return g_ltlsynt_timeout_ms.load(); }

}  // namespace spot_internal

namespace {

using spot_internal::join_comma;

// Whether a signal ended the child, in ProcessResult's 128 + signal encoding.
// SPOT's own exits are 0, 1 and 2, so the encoding is unambiguous here. The
// caller checks m_timed_out first, since a timeout is this process's SIGKILL.
bool exited_on_signal(const ProcessResult& result) {
    return result.m_exit_code > 128;
}

// ltlsynt refuses a formula needing more acceptance sets than SPOT's
// compile-time ceiling, 32 unless SPOT was configured with
// --enable-max-accsets=N. It is telling us it cannot answer, which is what a
// timeout says too, so it resolves to undecided rather than ending the run.
// Matched by signature rather than folded into the fallback for the reason
// parse_realizability_output throws on everything else: output nobody has
// recognised must never be read as a verdict.
bool is_acceptance_set_limit_error(const ProcessResult& result) {
    return result.m_output.find("Too many acceptance sets used") !=
           std::string::npos;
}

std::optional<bool> parse_realizability_output(const ProcessResult& result) {
    if (result.m_output.find("UNREALIZABLE") != std::string::npos) {
        return false;
    }
    if (result.m_output.find("REALIZABLE") != std::string::npos) {
        return true;
    }
    if (is_acceptance_set_limit_error(result)) {
        return std::nullopt;
    }
    // ltlsynt's output crossed a process boundary and didn't match either
    // expected form: don't let assert() (a no-op in release builds) treat
    // this as UNREALIZABLE and cache a fabricated result.
    throw std::runtime_error("unrecognized ltlsynt output: " + result.m_output);
}

// The ltlsynt invocation for a query over @p inputs and @p outputs. The
// controller is asked for only where it may be stored. ltlsynt prints the
// verdict line first either way, and on the measured queries the strategy
// cost nothing beyond the verdict.
// SPOT 2.15.1's ltlsynt, with its default --decompose=yes, answered
// UNREALIZABLE for some realizable specifications with a `G F` assumption (5%
// of the distinct UNREALIZABLE answers on liquid-mixer), which Spot issue #651
// fixed in 2.16. The minimal case, realized by v := e, guards a downgrade:
//
//     echo 'GF l -> (X(l | !l) & (v <-> e))' |
//         ltlsynt --realizability -F - --ins=e,l
std::vector<std::string> ltlsynt_command(
    const std::string& ltlsynt, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, bool wants_controller) {
    std::vector<std::string> command = {
        ltlsynt, wants_controller ? "--hoaf" : "--realizability", "-F", "-"};
    if (!inputs.empty()) {
        command.push_back("--ins=" + join_comma(inputs));
    } else if (!outputs.empty()) {
        command.push_back("--outs=" + join_comma(outputs));
    }
    return command;
}

// The verdict of an ltlsynt run that finished, with the controller it printed
// after a REALIZABLE line into @p controller. With a controller in the output
// only the first line is the verdict: the HOA after it names atoms, and an
// output may be spelt in capitals.
std::optional<bool> read_ltlsynt_output(const ProcessResult& result,
                                        std::string& controller) {
    const std::string& output = result.m_output;
    if (output.rfind("REALIZABLE\nHOA:", 0) == 0) {
        controller = output.substr(output.find('\n') + 1);
        return true;
    }
    const std::size_t strategy = output.find("\nHOA:");
    if (strategy == std::string::npos) {
        return parse_realizability_output(result);
    }
    ProcessResult verdict_only = result;
    verdict_only.m_output.resize(strategy);
    return parse_realizability_output(verdict_only);
}

// Runs @p command on @p formula_line under the per-call timeout, setting
// @p reasked when the decomposed attempt overran the decompose budget and a
// second exec without decomposition gave the result. A re-asked result's wall
// and CPU time are both attempts'.
//
// Neither decomposition setting wins alone on SPOT 2.16.1. With it, 5 of 80
// slow lift queries time out at 10 s, and without it all 5 decide in under
// 0.25 s; without it, 21 of liquid-mixer's 1,561 queries time out, and with it
// none take over 50 ms. So the decomposed attempt gets the budget, and only one
// that overruns it pays a second exec.
//
// @p spent is time a decomposed attempt of the same query has already had
// (the escalate backend's short first attempt). It comes off both the
// decompose budget and the timeout, so the query's ltlsynt time stays within
// the timeout; a budget it exhausts goes straight to the undecomposed attempt.
ProcessResult run_ltlsynt(std::vector<std::string> command,
                          const std::string& formula_line, bool& reasked,
                          std::chrono::milliseconds spent) {
    auto timeout = std::chrono::milliseconds(g_ltlsynt_timeout_ms.load());
    auto budget =
        std::chrono::milliseconds(g_ltlsynt_decompose_budget_ms.load());
    if (spent.count() > 0) {
        if (timeout.count() > 0) {
            // Never 0, which would mean no timeout at all.
            timeout = std::max(timeout - spent, std::chrono::milliseconds{1});
        }
        if (budget.count() > 0 && budget <= spent) {
            reasked = true;
            command.emplace_back("--decompose=no");
            return execute_and_capture_with_input(command, formula_line,
                                                  timeout);
        }
        budget -= spent;
    }
    const bool two_attempts =
        budget.count() > 0 && (timeout.count() == 0 || budget < timeout);
    ProcessResult first = execute_and_capture_with_input(
        command, formula_line, two_attempts ? budget : timeout);
    reasked = two_attempts && first.m_timed_out;
    if (!reasked) {
        return first;
    }
    command.emplace_back("--decompose=no");
    ProcessResult second = execute_and_capture_with_input(
        command, formula_line,
        timeout.count() == 0 ? timeout : timeout - budget);
    second.m_wall_s += first.m_wall_s;
    second.m_cpu_s += first.m_cpu_s;
    return second;
}

// Whether ltlsynt would play @p ltl with no environment inputs. With no
// declared inputs it is told `--outs`, and any atom outside that list becomes
// an input, so every atom the formula mentions must be a declared output. A
// formula the parser cannot read is left to ltlsynt.
bool plays_without_environment(const std::string& ltl,
                               const std::vector<std::string>& inputs,
                               const std::vector<std::string>& outputs) {
    if (!inputs.empty()) {
        return false;
    }
    const std::optional<Formula> parsed = Formula::try_parse(ltl);
    if (!parsed.has_value()) {
        return false;
    }
    std::unordered_set<std::string> atoms;
    collect_atoms(*parsed, atoms);
    const std::unordered_set<std::string> output_set(outputs.begin(),
                                                     outputs.end());
    return std::all_of(
        atoms.begin(), atoms.end(), [&output_set](const std::string& name) {
            return name == "true" || name == "false" || name == "1" ||
                   name == "0" || output_set.count(name) != 0;
        });
}

// With no inputs the environment makes no choice, so the query is
// satisfiability: a satisfying word is a strategy the system plays blind, and
// Mealy and Moore coincide. On lift-plus-cruise-mini, 72 queries took a median
// 0.538s in ltlsynt and 0.028s in black, with every verdict agreeing. black
// goes first because SPOT's satisfiability stage is the slow side on whole
// specifications. Returns nullopt for a query with an environment, and for an
// undecided or failed answer, which falls through to ltlsynt: it may still
// decide the query within its own budget.
std::optional<bool> decide_without_environment(
    const std::string& ltl, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs) {
    if (!plays_without_environment(ltl, inputs, outputs)) {
        return std::nullopt;
    }
    try {
        return global_sat_checker().check_satisfiability_by_black(ltl);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

thread_local bool t_speculative = false;

// Folds one ltlsynt exec's outcome into the checker's counts. The caller holds
// m_cache_mutex.
void count_exec_outcome(const ProcessResult& result,
                        const std::optional<bool>& realizable) {
    using Checker = RealizabilityChecker;
    if (!result.m_timed_out && !realizable.has_value()) {
        Checker::n_capability_errors++;
    }
    if (t_speculative) {
        Checker::n_speculative_execs++;
    }
    if (realizable.has_value()) {
        ++(*realizable ? Checker::n_exec_realizable
                       : Checker::n_exec_unrealizable);
        const double wall = result.m_wall_s;
        Checker::n_decided_over_1s += static_cast<std::size_t>(wall > 1.0);
        Checker::n_decided_over_2s += static_cast<std::size_t>(wall > 2.0);
        Checker::n_decided_over_5s += static_cast<std::size_t>(wall > 5.0);
        Checker::slowest_decided_s = std::max(Checker::slowest_decided_s, wall);
    }
}

}  // namespace

RealizabilityChecker& global_real_checker() {
    static RealizabilityChecker instance;
    return instance;
}

const ToolPath& spot_bin_dir_source() {
#ifdef SPOT_BIN_DIR
    static const ToolPath k_dir =
        tool_path_from_env("PEREDUR_SPOT_BIN_DIR", SPOT_BIN_DIR);
#else
    static const ToolPath k_dir;
    assert(false);
#endif
    return k_dir;
}

std::string spot_bin_dir() { return spot_bin_dir_source().m_path; }

const ToolVersion& spot_version() {
    // The first line reads `<path> (spot) 2.16.3`; the path is recorded apart.
    static const ToolVersion k_version =
        probe_tool_version({ltlsynt_path(), "--version"}, "(spot)");
    return k_version;
}

std::string ltlsynt_path() { return spot_bin_dir() + "/ltlsynt"; }

std::string autfilt_path() { return spot_bin_dir() + "/autfilt"; }

const ToolPath& spot_server_path_source() {
#ifdef SPOT_SERVER_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_SPOT_SERVER_PATH", SPOT_SERVER_PATH);
#else
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_SPOT_SERVER_PATH", "");
#endif
    return k_path;
}

bool configure_spot_server(bool enabled, bool warn) {
    if (!enabled) {
        set_tool_server(ToolServerSlot::Spot, {});
        return false;
    }
    const ToolPath& server = spot_server_path_source();
    std::string refusal;
    if (server.m_path.empty()) {
        refusal = "this build has no spot-forkserver";
    } else if (spot_bin_dir_source().m_from_env && !server.m_from_env) {
        refusal =
            "PEREDUR_SPOT_BIN_DIR is set and PEREDUR_SPOT_SERVER_PATH is not, "
            "and the built server may be another Spot than those tools";
    } else if (access(server.m_path.c_str(), X_OK) != 0) {
        refusal = server.m_path + " cannot be run";
    }
    if (!refusal.empty()) {
        if (warn) {
            std::cerr << "peredur: runtime.spot_server is on, but " << refusal
                      << "; running the Spot tools as execs\n";
        }
        set_tool_server(ToolServerSlot::Spot, {});
        return false;
    }
    std::vector<std::string> served = {ltlsynt_path(), ltlfilt_path(),
                                       ltl2tgba_path(), ltlf2dfa_path(),
                                       autfilt_path()};
    // The server links this build's tools/breach, which an override replaces.
    if (!breach_path_source().m_from_env || server.m_from_env) {
        served.push_back(breach_path());
    }
    set_tool_server(ToolServerSlot::Spot, {server.m_path, std::move(served)});
    return true;
}

void RealizabilityChecker::set_timeout(std::chrono::milliseconds timeout) {
    g_ltlsynt_timeout_ms.store(timeout.count());
}

void RealizabilityChecker::set_symbolic_backend(bool enabled, bool shadow) {
    g_symbolic_enabled.store(enabled || shadow);
    g_symbolic_shadow.store(shadow);
}

void RealizabilityChecker::set_symbolic_escalation(
    bool enabled, std::chrono::milliseconds after,
    std::chrono::milliseconds budget) {
    g_symbolic_escalate.store(enabled);
    g_escalate_after_ms.store(after.count());
    g_escalate_budget_ms.store(budget.count());
}

void RealizabilityChecker::set_symbolic_timeout(
    std::chrono::milliseconds timeout) {
    g_symbolic_timeout_ms.store(timeout.count());
}

void RealizabilityChecker::set_decompose_budget(
    std::chrono::milliseconds budget) {
    g_ltlsynt_decompose_budget_ms.store(budget.count());
}

void set_ltl2tgba_timeout(std::chrono::milliseconds timeout) {
    g_ltl2tgba_timeout_ms.store(timeout.count());
}

std::chrono::milliseconds ltl2tgba_timeout() {
    return std::chrono::milliseconds(g_ltl2tgba_timeout_ms.load());
}

std::string ltl2tgba_path() { return spot_bin_dir() + "/ltl2tgba"; }

std::string ltlf2dfa_path() { return spot_bin_dir() + "/ltlf2dfa"; }

std::string run_ltlf2dfa_for_counting(const std::string& formula) {
    // No `ltlfilt --simplify` pre-pass here, unlike the black caller.
    // The translator simplifies internally, so it is redundant -- and ltlfilt
    // --simplify blows up super-exponentially on the deeply nested-X
    // conjunctions this path builds for atom-rich, deep-horizon requirement
    // pairs (e.g. WithinTicks(20) over ~10 atoms): ~1s at 12 ticks, ~21s at
    // 15, unbounded by 20, where the translator yields the identical automaton
    // from the raw formula in milliseconds. Passing the formula straight
    // through avoids that cliff. The canonical key, not the renamed one: the
    // value is an automaton whose transitions are labelled with the atoms
    // themselves, so a caller reading it back needs its own names on those
    // labels (see formula_key.hpp).
    const std::string& key = formula_key::canonical(formula);
    static std::unordered_map<std::string, std::string> cache;
    // Formulae whose determinization was abandoned at the budget or killed.
    // Memoised like the automata themselves: the blowup is a property of the
    // formula, not of the moment, so re-running it buys the same timeout or
    // the same out-of-memory kill at full price, and the pair scores as
    // unknown either way.
    static std::unordered_set<std::string> timed_out;
    static std::mutex cache_mutex;
    {
        const std::scoped_lock lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            Ltl2tgbaStats::n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Ltl2tgba);
            return found->second;
        }
        if (timed_out.count(key) != 0) {
            // Same error as the exec would have raised, so a caller sees one
            // behaviour whether or not this formula has been tried before.
            Ltl2tgbaStats::n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Ltl2tgba);
            throw Ltl2tgbaAbandoned("ltlf2dfa abandoned for formula: " +
                                    formula);
        }
        Ltl2tgbaStats::n_cache_misses++;
        SolverCallStats::record_call(SolverTool::Ltl2tgba);
    }
    const std::string binary = ltlf2dfa_path();
    assert(access(binary.c_str(), F_OK) == 0);
    const auto timeout =
        std::chrono::milliseconds(g_ltl2tgba_timeout_ms.load());
    // ltlf2dfa, not `ltl2tgba -D`: its automaton is always deterministic, so a
    // count of its words is a count of traces, and it reads the formula over
    // finite traces, under which a conjunction never counts more traces than
    // either conjunct (see count_traces).
    const ProcessResult result = execute_and_capture_with_input(
        {binary, "-H", "-F", "-"}, spot_formula_line(key), timeout);
    if (result.m_timed_out) {
        // The determinization did not finish within budget. The similarity
        // term that asked scores it as unknown, rather than caching a partial
        // result or stalling the run. execute_and_capture has already
        // SIGKILLed and reaped the child, so no process is left behind.
        {
            const std::scoped_lock lock(cache_mutex);
            record_exec<Ltl2tgbaStats>(result, SolverTool::Ltl2tgba);
            timed_out.insert(key);
        }
        throw Ltl2tgbaAbandoned("ltlf2dfa timed out for formula: " + formula);
    }
    if (is_tautology_print_error(result)) {
        // The formula is a tautology: it accepts every trace, so the universal
        // automaton is the correct result, not a scoring failure. Substituting
        // it (rather than letting the throw drop the individual) keeps a
        // genuinely-true formula from counting against the run's
        // max_scoring_failure_rate tolerance.
        const std::scoped_lock lock(cache_mutex);
        record_exec<Ltl2tgbaStats>(result, SolverTool::Ltl2tgba);
        Ltl2tgbaStats::n_tautology_substitutions++;
        cache.emplace(key, k_universal_hoa);
        return k_universal_hoa;
    }
    if (exited_on_signal(result)) {
        // A long nested-X determinisation can exhaust a memory-capped
        // campaign's cgroup, and the kernel kills the child. That says no more
        // about the formula than a timeout does, so it is scored the same way.
        {
            const std::scoped_lock lock(cache_mutex);
            record_exec<Ltl2tgbaStats>(result, SolverTool::Ltl2tgba);
            Ltl2tgbaStats::n_killed++;
            timed_out.insert(key);
        }
        throw Ltl2tgbaAbandoned("ltlf2dfa killed by signal " +
                                std::to_string(result.m_exit_code - 128) +
                                " for formula: " + formula);
    }
    if (result.m_exit_code != 0) {
        // A non-zero exit here (e.g. a subprocess spawn failure under heavy
        // concurrent forking) must not be cached as a successful result
        throw std::runtime_error("ltlf2dfa exited with code " +
                                 std::to_string(result.m_exit_code) +
                                 " for formula: " + formula);
    }
    const std::scoped_lock lock(cache_mutex);
    record_exec<Ltl2tgbaStats>(result, SolverTool::Ltl2tgba);
    cache.emplace(key, result.m_output);
    return result.m_output;
}

SpeculativeQueryScope::SpeculativeQueryScope() : m_previous(t_speculative) {
    t_speculative = true;
}

SpeculativeQueryScope::~SpeculativeQueryScope() { t_speculative = m_previous; }

bool SpeculativeQueryScope::active() { return t_speculative; }

std::optional<bool> RealizabilityChecker::check_realizability(
    const Specification& specification) {
    const std::string conj_ltl = specification.to_ltl();
    return check_realizability_ltl(conj_ltl, environment_signals(specification),
                                   specification.m_out_atoms,
                                   fretish_sides_of(specification));
}

std::optional<bool> RealizabilityChecker::check_realizability_ltl(
    const std::string& ltl_formula, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs) {
    // No sides: a caller holding only a formula gets the memo alone.
    return check_realizability_ltl(ltl_formula, inputs, outputs,
                                   SpecificationSides{});
}

std::optional<bool> RealizabilityChecker::check_realizability_ltl(
    const std::string& ltl_formula, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, const SpecificationSides& sides) {
    const std::optional<bool> verdict =
        decide_realizability_ltl(ltl_formula, inputs, outputs, sides);
    // Every route to the verdict counts, a cache hit included, since a query
    // first asked speculatively is still one the walk went on to ask. Only the
    // FRETISH sides are recorded: proved_unrealizable is FRETISH-only.
    if (verdict == false && !sides.m_guarantee_requirements.empty() &&
        !SpeculativeQueryScope::active()) {
        const std::string scope = query_scope(sides, inputs, outputs);
        record_witness(scope + "\x1e" + ltl_formula, scope, sides);
    }
    return verdict;
}

bool RealizabilityChecker::reuse_pays() const {
    // A run whose input was not screened (the budget is unlimited, or the
    // caller is not a repair driver) keeps the store, as it had before the
    // gate. A running mean of exec time cannot stand in for the screen: lift's
    // first 800 execs averaged 13 ms, the small specifications' level, and its
    // cost sits in a slow tail later in the run.
    if (m_reuse_min_screen.count() <= 0 || BudgetScreen::observed_ms < 0) {
        return true;
    }
    const bool pays = BudgetScreen::observed_ms >= m_reuse_min_screen.count();
    ControllerReuseStats::n_gated += static_cast<std::size_t>(!pays);
    return pays;
}

std::optional<bool> RealizabilityChecker::decide_realizability_ltl(
    const std::string& ltl_formula, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, const SpecificationSides& sides) {
    // No `ltlfilt --simplify` pre-pass, matching run_ltlf2dfa_for_counting:
    // ltlsynt simplifies internally, and the specification formula is a
    // conjunction of the guarantees, which reproduces the deeply nested-X
    // shape that hangs ltlfilt --simplify for multi-guarantee deep-horizon
    // specs (e.g. two WithinTicks(20) guarantees with different responses --
    // reachable via mutate_timing, and re-checked here for every survivor).
    // ltlsynt decides the raw formula in milliseconds, so pass it straight
    // through. Unlike the black path, nothing here depends on the "0"/"1"
    // fold the pass would enable.
    const std::string& conj_ltl = ltl_formula;
    // The canonical key renames the atoms within each side of the partition,
    // which realizability is invariant under, and folds the declared lists
    // into it (see formula_key::realizability). It replaces the raw formula
    // and the two comma-joined lists this used to concatenate.
    const std::string& cache_key =
        formula_key::realizability(conj_ltl, inputs, outputs);
    const bool have_sides =
        !sides.m_assumptions.empty() || !sides.m_guarantees.empty();
    // Everything that has to match for a comparison to mean anything: the
    // caller's own discriminator and the alphabet the synthesiser plays over.
    const std::string scope = query_scope(sides, inputs, outputs);
    std::vector<int> assumption_ids;
    std::vector<int> guarantee_ids;
    // Only the FRETISH lowering is `(&A) -> (&G)` conjunct by conjunct, which
    // the per-guarantee check needs; TLSF wraps whole sections. It is the one
    // front end that passes a requirement per conjunct.
    const bool fretish_sides =
        have_sides && !sides.m_guarantee_requirements.empty() &&
        sides.m_guarantee_requirements.size() == sides.m_guarantees.size() &&
        sides.m_assumption_requirements.size() == sides.m_assumptions.size();
    std::optional<ReuseQuery> reuse;
    {
        const std::scoped_lock lock(m_cache_mutex);
        const auto found = m_cache.find(cache_key);
        if (found != m_cache.end()) {
            n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Ltlsynt);
            return found->second;
        }
        if (have_sides) {
            assumption_ids = intern_side(sides.m_assumptions,
                                         sides.m_assumption_requirements);
            guarantee_ids =
                intern_side(sides.m_guarantees, sides.m_guarantee_requirements);
            if (const auto verdict =
                    subsumed_verdict(scope, assumption_ids, guarantee_ids,
                                     signature_of(assumption_ids),
                                     signature_of(guarantee_ids))) {
                n_subsumed++;
                // Memoised like any other answer, so the scan is paid once per
                // distinct query rather than once per occurrence.
                m_cache.emplace(cache_key, verdict);
                return verdict;
            }
            if (const auto verdict = rule_subsumed_verdict(
                    scope, assumption_ids, guarantee_ids)) {
                n_rule_subsumed++;
                m_cache.emplace(cache_key, verdict);
                return verdict;
            }
        }
    }
    // The symbolic backend goes first. In shadow mode its verdict is held, and
    // every answer the rest of this function gives is checked against it.
    const std::optional<bool> symbolic_verdict =
        g_symbolic_enabled.load()
            ? decide_symbolically(
                  inputs, outputs, sides,
                  std::chrono::milliseconds(g_symbolic_timeout_ms.load()))
            : std::nullopt;
    if (symbolic_verdict.has_value() && !g_symbolic_shadow.load()) {
        const std::scoped_lock lock(m_cache_mutex);
        remember_verdict(cache_key, scope, have_sides, assumption_ids,
                         guarantee_ids, symbolic_verdict);
        return symbolic_verdict;
    }
    if (m_route_input_free) {
        if (const std::optional<bool> satisfiable =
                decide_without_environment(conj_ltl, inputs, outputs)) {
            check_shadow(symbolic_verdict, satisfiable, conj_ltl, inputs,
                         outputs, sides);
            // Recorded exactly as an ltlsynt verdict is, so the subsumption
            // passes read a routed answer like any other.
            const std::scoped_lock lock(m_cache_mutex);
            n_satisfiability_routed++;
            remember_verdict(cache_key, scope, have_sides, assumption_ids,
                             guarantee_ids, satisfiable);
            return satisfiable;
        }
    }
    {
        const std::scoped_lock lock(m_cache_mutex);
        if (fretish_sides && m_reuse_min_guarantees > 0 &&
            guarantee_ids.size() >= m_reuse_min_guarantees &&
            controller_reuse_available() && reuse_pays()) {
            reuse = reuse_query(scope, assumption_ids, guarantee_ids);
        } else {
            n_cache_misses++;
            SolverCallStats::record_call(SolverTool::Ltlsynt);
        }
    }
    if (reuse.has_value() && settled_by_controller(*reuse, cache_key)) {
        check_shadow(symbolic_verdict, true, conj_ltl, inputs, outputs, sides);
        return true;
    }
    const std::string ltlsynt = ltlsynt_path();
    assert(access(ltlsynt.c_str(), F_OK) == 0);
    const std::vector<std::string> command =
        ltlsynt_command(ltlsynt, inputs, outputs, reuse.has_value());
    bool reasked = false;
    ProcessResult result;
    if (const std::optional<bool> escalated = run_ltlsynt_escalating(
            command, spot_formula_line(conj_ltl), have_sides, inputs, outputs,
            sides, result, reasked)) {
        const std::scoped_lock lock(m_cache_mutex);
        remember_verdict(cache_key, scope, have_sides, assumption_ids,
                         guarantee_ids, escalated);
        return escalated;
    }
    // A timed-out query is undecided, not unrealizable. Which of the two is
    // the safe reading depends on the question being asked -- admitting a
    // repair wants "unrealizable", the well-separation check wants
    // "realizable" -- so the direction is the caller's to pick, and this
    // reports nullopt rather than picking one for everybody.
    std::string controller;
    const std::optional<bool> realizable =
        result.m_timed_out ? std::nullopt
                           : read_ltlsynt_output(result, controller);
    if (reuse.has_value() && !controller.empty()) {
        store_controller(*reuse, controller);
    }
    {
        const std::scoped_lock lock(m_cache_mutex);
        record_exec<RealizabilityChecker>(result, SolverTool::Ltlsynt);
        count_exec_outcome(result, realizable);
        if (reasked) {
            n_decompose_reasks++;
            n_reasks_decided +=
                static_cast<std::size_t>(realizable.has_value());
        }
        // Undecided is memoised like any other outcome, for the reason the
        // ltlfilt cache gives: a formula that blew the budget once will blow it
        // every time, and re-paying that wait per occurrence is the stall the
        // timeout exists to avoid. What #74 had to remove was caching a
        // *verdict* nobody decided; nullopt is not one, so every caller still
        // picks its own direction on every hit.
        remember_verdict(cache_key, scope, have_sides, assumption_ids,
                         guarantee_ids, realizable);
    }
    check_shadow(symbolic_verdict, realizable, conj_ltl, inputs, outputs,
                 sides);
    return realizable;
}

std::string ltlsynt_budget_screen(
    const std::function<std::optional<bool>()>& query,
    std::chrono::milliseconds budget) {
    if (budget.count() <= 0) {
        return {};
    }
    const auto start = std::chrono::steady_clock::now();
    // A raising query is an undecided one, exactly as a timeout is, and is
    // caught for the same reason the input screen catches: this runs before the
    // driver's own handler, so letting it out ends the run with neither a
    // `fatal:` line nor a manifest. The screen is advisory either way -- it
    // times a query the run was about to make anyway -- so the cost of a raise
    // is the timing, not the run.
    std::optional<bool> decided;
    std::string error;
    try {
        decided = query();
    } catch (const std::exception& exc) {
        error = exc.what();
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);
    BudgetScreen::observed_ms = elapsed.count();
    BudgetScreen::decided = decided.has_value();
    if (!error.empty()) {
        return "warning: the input specification's own realizability query "
               "failed: " +
               error +
               "\n         The status objective cannot be decided for any "
               "candidate this tool rejects the same way.\n";
    }
    if (decided.has_value()) {
        return {};
    }
    // Elapsed is reported rather than the true cost, which is unobservable:
    // the child was killed at the budget, so all this says is "at least".
    return "warning: the input specification's own realizability query did "
           "not finish within runtime.ltlsynt_timeout_ms = " +
           std::to_string(budget.count()) +
           " ms.\n         Every realizability query this run makes is "
           "likely to be abandoned the same way, which leaves the status "
           "objective\n         constant, costs that budget per distinct "
           "candidate, and makes the final gate reject even a correct "
           "repair.\n         Raise runtime.ltlsynt_timeout_ms (0 disables "
           "the budget) if this run is meant to decide realizability.\n";
}

std::optional<bool> RealizabilityChecker::run_ltlsynt_escalating(
    const std::vector<std::string>& command, const std::string& formula_line,
    bool have_sides, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, const SpecificationSides& sides,
    ProcessResult& result, bool& reasked) {
    if (!have_sides || !escalation_open()) {
        result = run_ltlsynt(command, formula_line, reasked,
                             std::chrono::milliseconds{0});
        return std::nullopt;
    }
    const auto after = std::chrono::milliseconds(g_escalate_after_ms.load());
    ProcessResult first =
        execute_and_capture_with_input(command, formula_line, after);
    if (!first.m_timed_out) {
        result = std::move(first);
        return std::nullopt;
    }
    if (const std::optional<bool> escalated =
            escalate(first, inputs, outputs, sides)) {
        return escalated;
    }
    // symgame gave no verdict: ltlsynt resumes with what remains of its
    // budgets, and the query carries both attempts' time.
    result = run_ltlsynt(command, formula_line, reasked, after);
    result.m_wall_s += first.m_wall_s;
    result.m_cpu_s += first.m_cpu_s;
    return std::nullopt;
}

bool RealizabilityChecker::escalation_open() {
    if (!g_symbolic_escalate.load()) {
        return false;
    }
    const auto after = std::chrono::milliseconds(g_escalate_after_ms.load());
    const auto timeout = std::chrono::milliseconds(g_ltlsynt_timeout_ms.load());
    if (after.count() <= 0 || (timeout.count() > 0 && after >= timeout)) {
        return false;
    }
    const std::scoped_lock lock(m_cache_mutex);
    if (SymbolicStats::n_escalations < k_escalation_trial ||
        SymbolicStats::n_escalations_decided * k_escalation_min_decided_ratio >=
            SymbolicStats::n_escalations) {
        return true;
    }
    if (!SymbolicStats::escalation_stopped) {
        SymbolicStats::escalation_stopped = true;
        SymbolicStats::n_escalations_at_stop = SymbolicStats::n_escalations;
    }
    return false;
}

std::optional<bool> RealizabilityChecker::escalate(
    const ProcessResult& short_attempt, const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, const SpecificationSides& sides) {
    // Sides without roles (the well-separation queries) never reach symgame,
    // so they are not escalations and do not count towards the stop.
    if (!symbolic::roles_of(sides).has_value()) {
        return std::nullopt;
    }
    const std::optional<bool> verdict = decide_symbolically(
        inputs, outputs, sides,
        std::chrono::milliseconds(g_escalate_budget_ms.load()));
    const std::scoped_lock lock(m_cache_mutex);
    SymbolicStats::n_escalations++;
    if (verdict.has_value()) {
        SymbolicStats::n_escalations_decided++;
        // The cut was this backend's choice, not ltlsynt running out of its
        // budget, so the attempt's time counts and its kill does not.
        ProcessResult cut = short_attempt;
        cut.m_timed_out = false;
        record_exec<RealizabilityChecker>(cut, SolverTool::Ltlsynt);
    }
    return verdict;
}

std::optional<bool> RealizabilityChecker::decide_symbolically(
    const std::vector<std::string>& inputs,
    const std::vector<std::string>& outputs, const SpecificationSides& sides,
    std::chrono::milliseconds timeout) {
    // Empty sides, as the well-separation queries pass, have no roles.
    const std::optional<std::vector<symbolic::Conjunct>> roles =
        symbolic::roles_of(sides);
    if (!roles.has_value()) {
        return std::nullopt;
    }
    std::vector<std::string> keys;
    keys.reserve(roles->size());
    for (const symbolic::Conjunct& conjunct : *roles) {
        keys.push_back(symbolic::decline_key(conjunct));
    }
    {
        const std::scoped_lock lock(m_cache_mutex);
        for (const std::string& key : keys) {
            if (m_symbolic_declined.count(key) != 0) {
                SymbolicStats::n_cached_declines++;
                return std::nullopt;
            }
        }
    }
    for (std::size_t idx = 0; idx < roles->size(); ++idx) {
        if (symbolic::screened_out((*roles)[idx])) {
            const std::scoped_lock lock(m_cache_mutex);
            SymbolicStats::n_screened++;
            m_symbolic_declined.insert(keys[idx]);
            return std::nullopt;
        }
    }
    const std::string query = symbolic::query_text(*roles, inputs, outputs);
    ProcessResult result;
    bool raised = false;
    try {
        result = execute_and_capture_with_input({symgame_path_source().m_path},
                                                query, timeout);
    } catch (const std::exception& error) {
        raised = true;
        result.m_output = error.what();
    }
    const symbolic::Outcome outcome =
        raised ? symbolic::Outcome{std::nullopt, false, std::nullopt, true}
               : symbolic::read_outcome(result, roles->size());
    const std::scoped_lock lock(m_cache_mutex);
    record_exec<SymbolicStats>(result, SolverTool::Symgame);
    SymbolicStats::n_runs++;
    SolverCallStats::record_call(SolverTool::Symgame);
    if (outcome.m_verdict.has_value()) {
        SymbolicStats::n_decided++;
    }
    if (outcome.m_declined) {
        SymbolicStats::n_declined++;
        if (outcome.m_declined_index.has_value()) {
            m_symbolic_declined.insert(keys[*outcome.m_declined_index]);
        }
    }
    if (outcome.m_error) {
        SymbolicStats::n_errors++;
        const std::string report = "symgame gave no answer (exit " +
                                   std::to_string(result.m_exit_code) +
                                   "): " + result.m_output + "\nquery:\n" +
                                   query;
        if (g_symbolic_shadow.load()) {
            std::cerr << "fatal: " << report;
            std::abort();
        }
        // Once per run: the query falls back to ltlsynt, and the counter in
        // run.json says how often.
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) {
            std::cerr << "warning: " << report
                      << "This and any later such query falls back to "
                         "ltlsynt.\n";
        }
    }
    return outcome.m_verdict;
}

void RealizabilityChecker::check_shadow(const std::optional<bool>& symbolic,
                                        const std::optional<bool>& engine,
                                        const std::string& ltl_formula,
                                        const std::vector<std::string>& inputs,
                                        const std::vector<std::string>& outputs,
                                        const SpecificationSides& sides) {
    if (!symbolic.has_value() || !engine.has_value()) {
        return;
    }
    if (*symbolic == *engine) {
        const std::scoped_lock lock(m_cache_mutex);
        SymbolicStats::n_shadow_agreements++;
        return;
    }
    auto name = [](bool realizable) {
        return realizable ? "REALIZABLE" : "UNREALIZABLE";
    };
    const std::optional<std::vector<symbolic::Conjunct>> roles =
        symbolic::roles_of(sides);
    std::cerr << "fatal: the symbolic backend answered " << name(*symbolic)
              << " and the checker " << name(*engine) << " for\n"
              << ltl_formula << "\ninputs: " << join_comma(inputs)
              << "\noutputs: " << join_comma(outputs) << "\nsymgame query:\n"
              << (roles.has_value()
                      ? symbolic::query_text(*roles, inputs, outputs)
                      : std::string("(none)\n"));
    std::abort();
}
