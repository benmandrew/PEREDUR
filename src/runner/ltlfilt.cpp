#include "runner/ltlfilt.hpp"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "fingerprint/lasso.hpp"
#include "formula_key.hpp"
#include "profile.hpp"
#include "prop_formula/identifier.hpp"
#include "runner/formula_input.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/tool_paths.hpp"
#include "runner/tool_stats.hpp"

namespace {

// Per-call wall-clock budget for the ltlfilt exec, in milliseconds; 0 disables
// it. Set once at startup from Config::ltlfilt_timeout, read by every worker,
// hence atomic. The initial value mirrors that config default, for the callers
// that never load a config (the tests and the mucs/ltl tools).
//
// Unlike the ltlsynt and ltl2tgba budgets this defaults to a real value rather
// than to "off": ltlfilt's passes can blow up on the deep nested-X
// conjunctions the search builds (35e1467, PR #24), and every caller below
// degrades gracefully when it gets no answer, so a bounded wait costs only the
// wait itself.
std::atomic<std::int64_t> g_ltlfilt_timeout_ms{10'000};

// Guards every mutable static in this file: the memo cache below and the
// LtlfiltStats counters. One lock rather than one per structure, because the
// counters are shared across the entry points -- a lock of the cache's own
// would leave them written under two different mutexes, which is a race
// whatever the cache is doing. Held only around map lookups and counter
// arithmetic; every ltlfilt exec runs outside it, so the serialisation costs
// nothing against a subprocess spawn.
std::mutex g_ltlfilt_mutex;

// The longest rewrite rewrite_weak_operators accepts from `ltlfilt
// --remove-wm`, in bytes. SPOT keeps a formula as a DAG, so the rewrite of
// nested W, which copies each level's right operand, costs ltlfilt nothing
// to build, but printing it writes out every copy: the output doubles with
// each level. A PSP `bounded-existence` with `count: 16` under `before` reached
// several GB within the 300 s ltlfilt budget of compare, all of it buffered
// here, and was OOM-killed. 4 MiB is about three thousand times the 1000-1600
// characters of a whole-spec implication, and far beyond any query black
// decides in its 20 s budget; a rewrite this long is already no answer.
constexpr std::size_t k_remove_wm_output_limit = std::size_t{4} * 1024 * 1024;

std::chrono::milliseconds ltlfilt_timeout() {
    return std::chrono::milliseconds(g_ltlfilt_timeout_ms.load());
}

}  // namespace

void set_ltlfilt_timeout(std::chrono::milliseconds timeout) {
    g_ltlfilt_timeout_ms.store(timeout.count());
}

std::string ltlfilt_path() { return spot_bin_dir() + "/ltlfilt"; }

bool has_weak_operator(const std::string& formula) {
    for (std::size_t pos = 0; pos < formula.size(); ++pos) {
        if (formula[pos] != 'W' && formula[pos] != 'M') {
            continue;
        }
        const bool joined_left =
            pos > 0 && is_identifier_char(formula[pos - 1]);
        const bool joined_right =
            pos + 1 < formula.size() && is_identifier_char(formula[pos + 1]);
        if (!joined_left && !joined_right) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> rewrite_weak_operators(const std::string& formula) {
    PEREDUR_PROFILE_SCOPE("ltlfilt/rewrite_weak_operators");
    static std::unordered_map<std::string, std::optional<std::string>> cache;
    // Keyed on the canonical form, so that operand order and association,
    // which change nothing about the answer, stop buying an exec each. The
    // renamed key is not usable: the value is a formula, so it must come back
    // over the caller's own atom names, and SPOT prints a unary operator hard
    // against its operand (`F` over an atom `fk1` comes back as `Ffk1`), which
    // no tokenisation of the output can separate.
    const std::string& key = formula_key::canonical(formula);
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            LtlfiltStats::n_remove_wm_hits++;
            return found->second;
        }
        LtlfiltStats::n_remove_wm_execs++;
    }
    const auto remember = [&key](std::optional<std::string> result) {
        std::scoped_lock lock(g_ltlfilt_mutex);
        // Failures are cached like successes: a formula ltlfilt cannot
        // rewrite once it cannot rewrite ever, and a timeout that blew the
        // budget once will blow it again.
        cache.emplace(key, result);
        return result;
    };
    const std::string binary = ltlfilt_path();
    if (access(binary.c_str(), F_OK) != 0) {
        return remember(std::nullopt);
    }
    const ProcessResult result = execute_and_capture_capped(
        {binary, "--remove-wm", "-p", "-F", "-"}, spot_formula_line(key),
        k_remove_wm_output_limit, ltlfilt_timeout());
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        record_exec<LtlfiltStats>(result);
    }
    // A capped rewrite is cached as a failure: the same input prints the same
    // output, so it would pass the cap again.
    if (result.m_output_capped || result.m_exit_code != 0 ||
        result.m_output.empty()) {
        return remember(std::nullopt);
    }
    std::string rewritten = result.m_output;
    while (!rewritten.empty() && rewritten.back() == '\n') {
        rewritten.pop_back();
    }
    // --remove-wm is defined to eliminate both operators, so a survivor means
    // the rewrite did not do what its caller is relying on. Report no answer
    // rather than pass it on.
    if (rewritten.empty() || has_weak_operator(rewritten)) {
        return remember(std::nullopt);
    }
    return remember(rewritten);
}

std::optional<bool> spot_satisfiable(const std::string& formula,
                                     std::chrono::milliseconds timeout) {
    PEREDUR_PROFILE_SCOPE("ltlfilt/spot_satisfiable");
    const std::string binary = ltlfilt_path();
    if (access(binary.c_str(), F_OK) != 0) {
        return std::nullopt;
    }
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        LtlfiltStats::n_satisfiable_execs++;
    }
    const ProcessResult result =
        execute_and_capture_with_input({binary, "--satisfiable", "-F", "-"},
                                       spot_formula_line(formula), timeout);
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        record_exec<LtlfiltStats>(result);
    }
    // Tested before the exit code: the SIGKILL that ends a timed-out call
    // leaves a status this would otherwise read as a verdict.
    if (result.m_timed_out) {
        return std::nullopt;
    }
    // ltlfilt's filter convention, as in ltl_equivalent: 0 means the formula
    // matched the --satisfiable filter, 1 means it did not. Every other status
    // is a parse error or a crash, and reporting either as UNSAT would drop a
    // candidate over a spelling.
    if (result.m_exit_code == 0) {
        return true;
    }
    if (result.m_exit_code == 1) {
        return false;
    }
    return std::nullopt;
}

std::optional<bool> spot_satisfiable_by_emptiness(
    const std::string& formula, std::chrono::milliseconds timeout) {
    PEREDUR_PROFILE_SCOPE("ltlfilt/spot_satisfiable_by_emptiness");
    const ProcessResult automaton = execute_and_capture_with_input(
        {ltl2tgba_path(), "--low", "--any", "-H", "-F", "-"},
        spot_formula_line(formula), timeout);
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        EmptinessStats::n_execs++;
        record_exec<EmptinessStats>(automaton);
    }
    if (automaton.m_timed_out || automaton.m_exit_code != 0 ||
        automaton.m_output.rfind("HOA:", 0) != 0) {
        return std::nullopt;
    }
    // -c prints how many automata passed the filter, so "1" is an empty
    // automaton and "0" one that accepts a word.
    const ProcessResult empty = execute_and_capture_with_input(
        {autfilt_path(), "--is-empty", "-c", "-"}, automaton.m_output, timeout);
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        EmptinessStats::n_execs++;
        record_exec<EmptinessStats>(empty);
    }
    if (empty.m_timed_out) {
        return std::nullopt;
    }
    if (empty.m_output == "1\n") {
        return false;
    }
    if (empty.m_output == "0\n") {
        return true;
    }
    return std::nullopt;
}

std::optional<bool> spot_satisfiable_by_witness(
    const std::string& formula, std::chrono::milliseconds timeout) {
    PEREDUR_PROFILE_SCOPE("ltlfilt/spot_satisfiable_by_witness");
    const std::string& symgame = symgame_path_source().m_path;
    if (symgame.empty() || access(symgame.c_str(), X_OK) != 0) {
        return std::nullopt;
    }
    const ProcessResult result = execute_and_capture_with_input(
        {symgame, "--witness"}, spot_formula_line(formula), timeout);
    {
        std::scoped_lock lock(g_ltlfilt_mutex);
        WitnessStats::n_execs++;
        record_exec<WitnessStats>(result);
    }
    if (result.m_timed_out || result.m_exit_code != 0) {
        return std::nullopt;
    }
    // "SAT <loop> <positions>", then one line per position naming the atoms
    // true there.
    std::istringstream lines(result.m_output);
    std::string header;
    std::size_t loop_start = 0;
    std::size_t positions = 0;
    if (!(lines >> header >> loop_start >> positions) || header != "SAT" ||
        positions == 0 || loop_start >= positions) {
        return std::nullopt;
    }
    std::string line;
    std::getline(lines, line);
    std::vector<std::unordered_set<std::string>> letters;
    letters.reserve(positions);
    while (letters.size() < positions && std::getline(lines, line)) {
        std::istringstream atoms(line);
        std::unordered_set<std::string> letter;
        for (std::string atom; atoms >> atom;) {
            letter.insert(atom);
        }
        letters.push_back(std::move(letter));
    }
    if (letters.size() != positions) {
        return std::nullopt;
    }
    if (fingerprint::holds_on_lasso(formula, letters, loop_start) ==
        std::optional<bool>{true}) {
        return true;
    }
    return std::nullopt;
}

bool ltl_equivalent(const std::string& lhs, const std::string& rhs) {
    const std::string binary = ltlfilt_path();
    if (access(binary.c_str(), F_OK) != 0) {
        return true;
    }
    // Equivalence is symmetric, so the smaller side takes --equivalent-to,
    // which accepts only an argv string, and the larger goes on stdin. When
    // even the smaller would crowd MAX_ARG_STRLEN (see
    // execute_and_capture_with_input), both sides go on stdin as one query:
    // their exclusive or is unsatisfiable exactly when they are equivalent,
    // and -v keeps the exit-status convention below, printing (exit 0) only
    // an unsatisfiable formula.
    constexpr std::size_t k_argv_formula_limit = std::size_t{64} * 1024;
    const bool rhs_is_smaller = rhs.size() <= lhs.size();
    const std::string& argv_side = rhs_is_smaller ? rhs : lhs;
    const std::string& stdin_side = rhs_is_smaller ? lhs : rhs;
    const bool fits_argv = argv_side.size() <= k_argv_formula_limit;
    const std::vector<std::string> command =
        fits_argv
            ? std::vector<std::string>{binary, "--equivalent-to=" + argv_side,
                                       "-F", "-"}
            : std::vector<std::string>{binary, "-v", "--satisfiable", "-F",
                                       "-"};
    const std::string input =
        fits_argv ? spot_formula_line(stdin_side)
                  : spot_formula_line("(" + lhs + ") xor (" + rhs + ")");
    const ProcessResult result =
        execute_and_capture_with_input(command, input, ltlfilt_timeout());
    if (result.m_timed_out) {
        std::scoped_lock lock(g_ltlfilt_mutex);
        LtlfiltStats::n_timeouts++;
    }
    // ltlfilt's filter convention: exit 0 means the input formula (lhs)
    // matched (i.e. is equivalent to rhs); exit 1 means it didn't. Only exit 1
    // is a mismatch — any other status (parse error, crash, the SIGKILL from a
    // timeout) is inconclusive, and reported as equivalent rather than as a
    // false mismatch.
    return result.m_exit_code != 1;
}
