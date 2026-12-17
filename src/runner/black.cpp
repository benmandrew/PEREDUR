#include "runner/black.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "formula_key.hpp"
#include "profile.hpp"
#include "prop_formula.hpp"
#include "prop_formula/identifier.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/tool_stats.hpp"
#include "solver_calls.hpp"
#include "tool_paths.hpp"

namespace {

// First-stage budget for the SPOT satisfiability query. Every one of the 5,579
// queries taken from real runs was decided well inside it -- p99 15ms, max
// 140ms -- so this is not a throughput knob but a bound on the blowup case,
// where the automaton construction would otherwise run unboundedly.
// Deliberately not a config key: no campaign would sweep it, and the value
// follows from the measured distribution rather than from a preference.
// This codebase spells its boolean constants as atoms named "true"/"false"
// (see prop_formula.hpp). black parses those bare identifiers as free
// variables, so it reports e.g. "G(false)" satisfiable by holding the variable
// forever. It does read "True"/"False" as genuine constants, so rewrite whole
// tokens on the way in — without this, black is only ever correct about
// constants when ltlfilt happens to fold them away first, which it cannot do
// when the binary is missing or errors. SPOT needs no equivalent: ltlfilt and
// ltl2tgba already treat "true"/"false" as constants.
//
// SPOT's own spellings "0"/"1" are mapped for the mirror-image reason: black
// rejects them as a syntax error rather than misreading them, so any formula
// ltlfilt has printed aborts the run instead of answering it. Whole tokens
// only, so an atom named "g0" or a "10" keeps its digits — is_identifier_char
// counts digits, which is what makes the existing boundary test cover these.
std::string to_black_constants(const std::string& formula) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>,
                                4>
        k_constants{{{"true", "True"},
                     {"false", "False"},
                     {"1", "True"},
                     {"0", "False"}}};
    std::string out;
    out.reserve(formula.size());
    std::size_t pos = 0;
    while (pos < formula.size()) {
        bool rewritten = false;
        if (pos == 0 || !is_identifier_char(formula[pos - 1])) {
            for (const auto& [atom, constant] : k_constants) {
                const std::size_t end = pos + atom.size();
                if (formula.compare(pos, atom.size(), atom) != 0 ||
                    (end < formula.size() &&
                     is_identifier_char(formula[end]))) {
                    continue;
                }
                out.append(constant);
                pos = end;
                rewritten = true;
                break;
            }
        }
        if (!rewritten) {
            out.push_back(formula[pos]);
            ++pos;
        }
    }
    return out;
}

// SPOT spells the boolean constants "0" and "1", which black rejects outright
// as a syntax error — it has no numeric literal. Any string SPOT has touched
// can therefore arrive already decided, and must be answered here rather than
// forwarded: "0" is unsatisfiable, "1" is satisfiable.
std::optional<bool> constant_answer(const std::string& formula) {
    if (formula == "0") {
        return false;
    }
    if (formula == "1") {
        return true;
    }
    return std::nullopt;
}

// A formula as black is to read it: weak operators rewritten away, which
// black_answer explains, and the constants respelled. Every step is an
// equivalence, so a verdict or a model of the text is one of the formula.
struct BlackQuery {
    std::string m_text;
    // Set when the rewrite folded the formula to a constant, leaving no text.
    std::optional<bool> m_constant;
    // Set when a weak operator could not be rewritten away, leaving no text.
    bool m_unresolved = false;
};

// black groups `->` differently from SPOT, whose grammar every formula here is
// written in: it reads `a -> b & c` as `(a -> b) & c`, and `a -> b -> c` as
// `(a -> b) -> c`. scope_wrap emits both shapes unparenthesised (`m -> inner`
// over an unbounded trigger obligation, or over the true-condition one), so
// black was answering for a different formula on 85 of the 576 lowerings over
// every scope, condition type and timing up to three ticks. Formula renders
// every operand in parentheses, so its text leaves black nothing to group.
//
// It runs last, after to_black_constants: this parser has no numeric literal,
// so SPOT's "1" in a string ltlfilt has printed reads only once respelled.
std::string fully_parenthesised(const std::string& formula) {
    const std::optional<Formula> parsed = Formula::try_parse(formula);
    // Every query is built by requirement_to_ltl or the implication checks,
    // which this parser reads. Should one not be, black sees it as before.
    assert(parsed.has_value());
    return parsed.has_value() ? parsed->to_string() : formula;
}

BlackQuery prepare_black_query(const std::string& formula) {
    BlackQuery prepared;
    std::string query = formula;
    if (has_weak_operator(query)) {
        const std::optional<std::string> rewritten =
            rewrite_weak_operators(query);
        if (!rewritten.has_value()) {
            prepared.m_unresolved = true;
            return prepared;
        }
        query = *rewritten;
        if (const std::optional<bool> decided = constant_answer(query)) {
            prepared.m_constant = decided;
            return prepared;
        }
    }
    prepared.m_text = fully_parenthesised(to_black_constants(query));
    return prepared;
}

// black's -t takes whole seconds, so a budget rounds up (black_answer gives
// the reasons).
std::int64_t black_timeout_seconds(std::chrono::milliseconds budget) {
    return std::chrono::ceil<std::chrono::seconds>(budget).count();
}

// The one-state model of a formula already decided valid.
LassoModel any_word_model() {
    LassoModel model;
    model.m_states.emplace_back();
    return model;
}

// Guards SatisfiabilityChecker's static exec totals. Static like them, since
// black_model has no checker instance and every instance adds to one total.
std::mutex& black_stats_mutex() {
    static std::mutex mutex;
    return mutex;
}

}  // namespace

SatisfiabilityChecker& global_sat_checker() {
    static SatisfiabilityChecker instance;
    return instance;
}

const ToolPath& black_path_source() {
#ifdef BLACK_EXECUTABLE_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_BLACK_PATH", BLACK_EXECUTABLE_PATH);
#else
    static const ToolPath k_path;
    assert(false);
#endif
    return k_path;
}

std::string black_executable_path() { return black_path_source().m_path; }

const ToolPath& black_server_path_source() {
#ifdef BLACK_SERVER_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_BLACK_SERVER_PATH", BLACK_SERVER_PATH);
#else
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_BLACK_SERVER_PATH", "");
#endif
    return k_path;
}

bool configure_black_server(bool enabled, bool warn) {
    if (!enabled) {
        set_tool_server(ToolServerSlot::Black, {});
        return false;
    }
    const ToolPath& server = black_server_path_source();
    std::string refusal;
    if (server.m_path.empty()) {
        refusal = "this build has no black-server";
    } else if (black_path_source().m_from_env && !server.m_from_env) {
        refusal =
            "PEREDUR_BLACK_PATH is set and PEREDUR_BLACK_SERVER_PATH is not, "
            "and the built server may be another black than that one";
    } else if (access(server.m_path.c_str(), X_OK) != 0) {
        refusal = server.m_path + " cannot be run";
    }
    if (!refusal.empty()) {
        if (warn) {
            std::cerr << "peredur: runtime.black_server is on, but " << refusal
                      << "; running black as an exec\n";
        }
        set_tool_server(ToolServerSlot::Black, {});
        return false;
    }
    set_tool_server(ToolServerSlot::Black,
                    {server.m_path, {black_executable_path()}, true});
    return true;
}

const ToolVersion& black_version() {
    // `--version` prints a banner and the licence text; the version is the
    // one line that reads `version 25.09.0`.
    static const ToolVersion k_version =
        probe_tool_version({black_executable_path(), "--version"}, "version");
    return k_version;
}

std::optional<bool> SatisfiabilityChecker::check_satisfiability(
    const std::string& ltl_formula, QueryPolarity polarity) {
    // Satisfiability is invariant under a bijection on the atoms, so every
    // spelling and every naming of one query meets at its canonical renamed
    // form.
    //
    // No `ltlfilt --simplify` pass runs before the decision. It once supplied
    // a second key and folded formulae to constants, but on the search's own
    // queries it cost 8x the `--satisfiable` call it preceded: 299.2 s against
    // 28.0 s, 87% of a 343.6 s full-arbiter-aurus run.
    const std::string cache_key = formula_key::renamed(ltl_formula);
    {
        const std::shared_lock lock(m_cache_mutex);
        const auto found = m_cache.find(cache_key);
        if (found != m_cache.end()) {
            n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Black);
            return found->second;
        }
    }
    // A formula that is already a boolean constant is decided: "0" is
    // unsatisfiable, "1" is valid and therefore satisfiable. This is an
    // optimisation only: to_black_constants keeps black correct on these
    // formulae by itself.
    if (const std::optional<bool> decided = constant_answer(ltl_formula)) {
        n_constant_folded++;
        const std::scoped_lock lock(m_cache_mutex);
        m_cache.emplace(cache_key, decided);
        return decided;
    }
    n_cache_misses++;
    // Bounded by the caller's own budget as well as by m_spot_budget, so a
    // configured timeout still bounds SPOT's stage too -- otherwise a 1000ms
    // setting would admit a 1500ms query. A zero budget disables black's
    // timeout by convention; SPOT keeps its own either way, since the
    // unbounded automaton construction is the case m_spot_budget exists to
    // stop.
    const std::chrono::milliseconds spot_budget =
        m_timeout.count() == 0 ? m_spot_budget
                               : std::min(m_timeout, m_spot_budget);
    if (polarity == QueryPolarity::ExpectUnsat) {
        const std::optional<bool> answer =
            implication_answer(ltl_formula, spot_budget);
        const std::scoped_lock lock(m_cache_mutex);
        m_cache.emplace(cache_key, answer);
        return answer;
    }
    // SPOT first, on every query. It decides by automaton emptiness, so its
    // cost tracks the automaton's size rather than the verdict, and it settles
    // in tens of milliseconds the unsatisfiable queries black cannot finish:
    // at an X-chain depth of 640 it answers in 30ms where black exceeds 60s,
    // and asking black first timed out on 189 of 518 lift queries and 51 of
    // 385 pcar-v2-888 ones, all of which SPOT then proved UNSAT. Its SAT is
    // final too: see "Satisfiability route" in docs/dev/performance.md for why
    // no second check follows it.
    std::optional<bool> answer = spot_satisfiable(ltl_formula, spot_budget);
    if (answer.has_value()) {
        n_spot_decided++;
    } else {
        answer = black_answer(ltl_formula, m_timeout);
    }
    const std::scoped_lock lock(m_cache_mutex);
    m_cache.emplace(cache_key, answer);
    return answer;
}

std::optional<bool> SatisfiabilityChecker::check_satisfiability_by_black(
    const std::string& ltl_formula) {
    const std::string cache_key = formula_key::renamed(ltl_formula);
    {
        const std::shared_lock lock(m_cache_mutex);
        const auto found = m_cache.find(cache_key);
        if (found != m_cache.end()) {
            n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Black);
            return found->second;
        }
    }
    if (const std::optional<bool> decided = constant_answer(ltl_formula)) {
        n_constant_folded++;
        const std::scoped_lock lock(m_cache_mutex);
        m_cache.emplace(cache_key, decided);
        return decided;
    }
    n_cache_misses++;
    const std::optional<bool> answer = black_answer(ltl_formula, m_timeout);
    if (answer.has_value()) {
        const std::scoped_lock lock(m_cache_mutex);
        m_cache.emplace(cache_key, answer);
    }
    return answer;
}

std::optional<bool> SatisfiabilityChecker::implication_answer(
    const std::string& ltl_formula, std::chrono::milliseconds spot_budget) {
    // SPOT's blowup case is a large automaton, which happens on satisfiable
    // formulae -- chained `<->` over `G F` terms, period-2 counters -- and
    // those are precisely the ones black finds a model for in milliseconds.
    // An implication `A & !B` between two whole specifications is that case:
    // it holds rarely, so the query is nearly always satisfiable, and the
    // product automaton for `!B` grows with every guarantee. Over 48 sampled
    // humanoid-742 pairs SPOT needed 3-20s for each and black found a model
    // in 50-60ms.
    //
    // So SPOT gets a first look, which settles every query on the small
    // specifications, and then black is asked for a model. Only the probe's
    // SAT answer is taken: on a valid implication black runs out its bound,
    // so the probe's UNSAT is discarded and the query goes back to SPOT with
    // its full budget. An implication is established only by SPOT's UNSAT.
    //
    // A formula as long as a whole large specification skips the first look:
    // SPOT's automaton there takes longer than any first look, and the time
    // was spent on every pair before black answered.
    const std::chrono::milliseconds first_look =
        ltl_formula.size() >= k_implication_long_formula
            ? std::chrono::milliseconds{0}
            : std::min(spot_budget, k_implication_first_look);
    if (first_look.count() > 0) {
        const std::optional<bool> decided =
            spot_satisfiable(ltl_formula, first_look);
        if (decided.has_value()) {
            n_spot_decided++;
            return decided;
        }
    }
    const std::chrono::milliseconds probe_budget =
        m_timeout.count() == 0 ? m_model_probe_budget
                               : std::min(m_timeout, m_model_probe_budget);
    if (black_answer(ltl_formula, probe_budget) == std::optional<bool>{true}) {
        n_model_probe_sat++;
        return true;
    }
    if (spot_budget > first_look) {
        const std::optional<bool> decided =
            spot_satisfiable(ltl_formula, spot_budget);
        if (decided.has_value()) {
            n_spot_decided++;
            return decided;
        }
    }
    // An unsatisfiable query is one black proves only by exhausting a
    // completeness bound, so a second black call with a longer budget buys a
    // second subprocess and the same non-answer.
    n_escalations_declined++;
    return std::nullopt;
}

std::optional<bool> SatisfiabilityChecker::black_answer(
    const std::string& ltl_formula, std::chrono::milliseconds budget) {
    const std::string black = black_executable_path();
    assert(access(black.c_str(), F_OK) == 0);
    // -t is never omitted. black has no default timeout of its own, so an
    // unbounded solve parks a scoring-pool thread for as long as it takes,
    // and the search loses a worker rather than an individual.
    //
    // Round up: black's -t takes whole seconds, and truncating turned any
    // sub-second budget into "-t 0", which disables black's own timeout and
    // left the outer deadline as the only one. Rounding up also keeps the
    // inner timeout the looser of the two, so black still gets its chance to
    // answer "UNKNOWN" cleanly before the outer deadline SIGKILLs it. A zero
    // budget stays zero, which disables both sides at once and leaves nothing
    // bounding the solve; the config default is 1000 ms and no shipped
    // configuration sets zero.
    const std::int64_t timeout_s = black_timeout_seconds(budget);
    // The formula is black-compatible because it comes from requirement_to_ltl
    // or implication check construction, never from SPOT's printer: black
    // rejects "0"/"1" and does not support "xor".
    //
    // Weak until is the exception, and it is a soundness problem rather than a
    // parsing one. black reads "a W b" as weak until, exactly as SPOT writes
    // it -- its own trace checker defines it as `G a | (a U b)`. But its
    // infinite-trace encoding puts a negated one into NNF as `(!a) M (!b)`,
    // and the loop-closure rules recognise only F and U as eventualities, so
    // an M request is never forced to be fulfilled and a lasso that never
    // satisfies it is accepted. A validity check is phrased as "is !(phi)
    // unsatisfiable", which puts every W under exactly one negation, so black
    // answers SAT where the truth is UNSAT -- a guarantee that says nothing
    // then reads as one that says something, and the vacuity screen passes it.
    // Confirmed against black 25.09.0 (encoding.cpp `_get_ev` handles only
    // `eventually` and `until`); `(G !a) & (a M b)` is SAT there, and black's
    // own `check` rejects the model its `solve` returns. Unchanged from
    // v0.10.8 to v26.05.0, so no upgrade retires this.
    //
    // Rewriting W and M away in terms of U and R keeps black on the operators
    // its loop rules do cover. Guarded by a lexical scan, so the overwhelming
    // majority of queries -- every FRETISH one, since requirement_to_ltl never
    // emits W -- pay nothing.
    const BlackQuery query = prepare_black_query(ltl_formula);
    if (query.m_unresolved) {
        // No answer beats a wrong one: every caller treats nullopt
        // conservatively and keeps the candidate, whereas black's answer
        // here would be confidently wrong in the direction that admits a
        // vacuous repair.
        n_weak_operator_unresolved++;
        return std::nullopt;
    }
    // --remove-wm routinely folds to a constant a formula the guard above
    // saw unfolded. Cache it: the answer cost an ltlfilt exec, and it is
    // the same answer for every query sharing the key.
    if (query.m_constant.has_value()) {
        n_constant_folded++;
        return query.m_constant;
    }
    // On stdin (`-` names it) rather than as `-f`, for the argv limit
    // execute_and_capture_with_input describes. black reads the whole input
    // as one formula, so line breaks need no treatment here.
    const std::vector<std::string> command = {black, "solve", "-t",
                                              std::to_string(timeout_s), "-"};
    n_black_calls++;
    SolverCallStats::record_call(SolverTool::Black);
    const ProcessResult result =
        execute_and_capture_with_input(command, query.m_text, budget);
    const std::scoped_lock lock(black_stats_mutex());
    record_exec<SatisfiabilityChecker>(result, SolverTool::Black);
    if (result.m_timed_out) {
        return std::nullopt;
    }
    // Check UNSAT before SAT: the former contains the latter as a substring.
    bool sat = false;
    if (result.m_output.find("UNSAT") != std::string::npos) {
        sat = false;
    } else if (result.m_output.find("SAT") != std::string::npos) {
        sat = true;
    } else if (result.m_output.find("UNKNOWN") != std::string::npos) {
        // black's own internal timeout fired before our outer deadline: it
        // exited normally with "UNKNOWN (stopped at k = N)".  Treat as
        // indeterminate, same as a process-level timeout.
        n_timeouts++;
        return std::nullopt;
    } else {
        // black's output crossed a process boundary and didn't match any
        // expected form: don't let assert() (a no-op in release builds) fall
        // through to __builtin_unreachable(), which is undefined behavior if
        // this branch is ever actually taken.
        throw std::runtime_error("unexpected output from black: " +
                                 result.m_output);
    }
    return sat;
}

std::optional<LassoModel> parse_black_model(const std::string& json) {
    const nlohmann::json parsed =
        nlohmann::json::parse(json, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded() || !parsed.is_object() ||
        parsed.value("result", "") != "SAT") {
        return std::nullopt;
    }
    const auto model = parsed.find("model");
    if (model == parsed.end() || !model->is_object()) {
        return std::nullopt;
    }
    const auto states = model->find("states");
    const auto loop = model->find("loop");
    // No loop is a finite-trace model, which no lasso word represents.
    if (states == model->end() || !states->is_array() || states->empty() ||
        loop == model->end() || !loop->is_number_unsigned()) {
        return std::nullopt;
    }
    LassoModel out;
    out.m_states.reserve(states->size());
    for (const nlohmann::json& state : *states) {
        if (!state.is_object()) {
            return std::nullopt;
        }
        std::unordered_map<std::string, bool> values;
        for (const auto& [atom, value] : state.items()) {
            if (!value.is_string()) {
                return std::nullopt;
            }
            const auto& text = value.get_ref<const std::string&>();
            if (text == "true" || text == "false") {
                values.emplace(atom, text == "true");
            } else if (text != "undef") {
                return std::nullopt;
            }
        }
        out.m_states.push_back(std::move(values));
    }
    // black's loop index is the state the last one is followed by. At the
    // model's size it marks a model found with nothing left to fulfil, whose
    // every continuation is a model: black's own trace checker reads the
    // states past it as unconstrained.
    const auto loop_index = loop->get<std::size_t>();
    if (loop_index > out.m_states.size()) {
        return std::nullopt;
    }
    out.m_loop = std::min(loop_index, out.m_states.size() - 1);
    return out;
}

std::optional<std::string> black_query_text(const std::string& ltl_formula) {
    const BlackQuery query = prepare_black_query(ltl_formula);
    if (query.m_unresolved) {
        return std::nullopt;
    }
    if (query.m_constant.has_value()) {
        return std::string(*query.m_constant ? "True" : "False");
    }
    return query.m_text;
}

std::optional<LassoModel> black_model(const std::string& ltl_formula,
                                      std::chrono::milliseconds budget) {
    PEREDUR_PROFILE_SCOPE("black/model");
    if (const std::optional<bool> decided = constant_answer(ltl_formula)) {
        return *decided ? std::optional<LassoModel>{any_word_model()}
                        : std::nullopt;
    }
    const BlackQuery query = prepare_black_query(ltl_formula);
    if (query.m_unresolved) {
        return std::nullopt;
    }
    if (query.m_constant.has_value()) {
        return *query.m_constant ? std::optional<LassoModel>{any_word_model()}
                                 : std::nullopt;
    }
    const std::vector<std::string> command = {
        black_executable_path(),
        "solve",
        "-m",
        "-o",
        "json",
        "-t",
        std::to_string(black_timeout_seconds(budget)),
        "-"};
    SatisfiabilityChecker::n_black_calls++;
    SolverCallStats::record_call(SolverTool::Black);
    const ProcessResult result =
        execute_and_capture_with_input(command, query.m_text, budget);
    {
        const std::scoped_lock lock(black_stats_mutex());
        record_exec<SatisfiabilityChecker>(result, SolverTool::Black);
    }
    if (result.m_timed_out) {
        return std::nullopt;
    }
    return parse_black_model(result.m_output);
}
