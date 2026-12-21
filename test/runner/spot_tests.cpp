#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "requirement.hpp"
#include "runner/atom_names.hpp"
#include "runner/decided_index.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/spot_internal.hpp"
#include "runner/tool_paths.hpp"
#include "serialisation.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "spot_runner";

Requirement make_req(const std::string& trigger, const std::string& response,
                     Timing timing, std::string spec) {
    Requirement req{Formula(trigger), Formula(response), std::move(timing)};
    req.m_ltl = std::move(spec);
    return req;
}

// No timeout is configured in the tests, so every query below must come back
// decided; an undecided answer is a failure rather than a third case to fold
// into the expectation.
bool realizable(RealizabilityChecker& checker, const Specification& spec) {
    const std::optional<bool> decided = checker.check_realizability(spec);
    if (!decided.has_value()) {
        fail("spot-runner: ltlsynt reported undecided with no timeout set");
    }
    return *decided;
}

// Restores the process-global ltlsynt timeout, which expect() would otherwise
// leave set when it throws.
class ScopedLtlsyntTimeout {
   public:
    explicit ScopedLtlsyntTimeout(std::chrono::milliseconds timeout) {
        RealizabilityChecker::set_timeout(timeout);
    }
    ScopedLtlsyntTimeout(const ScopedLtlsyntTimeout&) = delete;
    ScopedLtlsyntTimeout& operator=(const ScopedLtlsyntTimeout&) = delete;
    ScopedLtlsyntTimeout(ScopedLtlsyntTimeout&&) = delete;
    ScopedLtlsyntTimeout& operator=(ScopedLtlsyntTimeout&&) = delete;
    ~ScopedLtlsyntTimeout() {
        RealizabilityChecker::set_timeout(std::chrono::milliseconds(0));
    }
};

// As above, for the counting path's budget.
class ScopedLtl2tgbaTimeout {
   public:
    explicit ScopedLtl2tgbaTimeout(std::chrono::milliseconds timeout) {
        set_ltl2tgba_timeout(timeout);
    }
    ScopedLtl2tgbaTimeout(const ScopedLtl2tgbaTimeout&) = delete;
    ScopedLtl2tgbaTimeout& operator=(const ScopedLtl2tgbaTimeout&) = delete;
    ScopedLtl2tgbaTimeout(ScopedLtl2tgbaTimeout&&) = delete;
    ScopedLtl2tgbaTimeout& operator=(ScopedLtl2tgbaTimeout&&) = delete;
    ~ScopedLtl2tgbaTimeout() {
        set_ltl2tgba_timeout(std::chrono::milliseconds(0));
    }
};

bool counting_succeeds(const std::string& formula) {
    try {
        run_ltlf2dfa_for_counting(formula);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

// Clears the variable however the test leaves, expect() throwing past the
// end of a case that fails. Tests set the environment between child runs,
// while no other thread reads it, so the unsafe calls are suppressed.
class ScopedEnvVar {
   public:
    explicit ScopedEnvVar(const char* name) : m_name(name) {}
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    ~ScopedEnvVar() { unsetenv(m_name); }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;
    ScopedEnvVar(ScopedEnvVar&&) = delete;
    ScopedEnvVar& operator=(ScopedEnvVar&&) = delete;

    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    void set(const char* value) const { setenv(m_name, value, 1); }
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    void clear() const { unsetenv(m_name); }

   private:
    const char* m_name;
};

// spot_bin_dir() and its four siblings each memoise their answer in a
// function-local static, so calling one of them twice under two environments
// cannot distinguish these cases. The helper underneath them is where the
// logic is, and is tested here rather than through any one caller.
TEST(test_tool_path_env_wins_over_compiled_default) {
    constexpr const char* k_var = "PEREDUR_TOOL_PATH_TEST";
    const ScopedEnvVar env(k_var);

    env.set("/override/bin");
    const ToolPath overridden = tool_path_from_env(k_var, "/compiled/bin");
    expect(overridden.m_path == "/override/bin",
           "tool-paths: a set, non-empty variable should win over the "
           "compiled-in default");
    expect(overridden.m_from_env,
           "tool-paths: an overridden path should report the environment as "
           "its source");
}

TEST(test_tool_path_empty_env_falls_back) {
    constexpr const char* k_var = "PEREDUR_TOOL_PATH_TEST";
    const ScopedEnvVar env(k_var);

    env.set("");
    const ToolPath resolved = tool_path_from_env(k_var, "/compiled/bin");
    expect(resolved.m_path == "/compiled/bin",
           "tool-paths: an empty variable should fall back to the compiled-in "
           "default");
    expect(!resolved.m_from_env,
           "tool-paths: a fallback path should not report the environment as "
           "its source");
}

TEST(test_tool_path_unset_env_falls_back) {
    constexpr const char* k_var = "PEREDUR_TOOL_PATH_TEST";
    const ScopedEnvVar env(k_var);

    env.clear();
    const ToolPath resolved = tool_path_from_env(k_var, "/compiled/bin");
    expect(resolved.m_path == "/compiled/bin",
           "tool-paths: an unset variable should fall back to the compiled-in "
           "default");
    expect(!resolved.m_from_env,
           "tool-paths: a fallback path should not report the environment as "
           "its source");
}

// The run manifest's version lines. A probe that fails must say why and return,
// since a run must not end because its provenance could not be read.
TEST(test_tool_version_probe_keeps_the_marked_line) {
    const ToolVersion found = probe_tool_version(
        {"/bin/sh", "-c",
         R"(printf 'BANNER\n  tool version 1.2 \r\nlicence\n')"},
        "version");
    expect(found.m_version == std::optional<std::string>("version 1.2"),
           "tool-version: the probe should keep the marked line from the "
           "marker on, trimmed at its end");
    expect(found.m_error.empty(),
           "tool-version: a probe that found its line should report no error");

    const ToolVersion unmarked =
        probe_tool_version({"/bin/sh", "-c", "echo 1.2"}, "version");
    expect(!unmarked.m_version && !unmarked.m_error.empty(),
           "tool-version: output without the marker should give no version "
           "and a reason");

    const ToolVersion failed = probe_tool_version(
        {"/bin/sh", "-c", "echo version 1.2; exit 3"}, "version");
    expect(!failed.m_version && failed.m_error == "exit status 3",
           "tool-version: a non-zero exit should give no version and name the "
           "status");

    const ToolVersion missing =
        probe_tool_version({"/nonexistent/peredur-tool", "--version"}, "v");
    expect(!missing.m_version && !missing.m_error.empty(),
           "tool-version: a missing binary should give no version and a "
           "reason, not throw");
}

TEST(test_tool_versions_read_the_built_tools) {
    const auto starts_with = [](const ToolVersion& probed,
                                std::string_view prefix) {
        return probed.m_version && probed.m_version->rfind(prefix, 0) == 0;
    };
    expect(starts_with(spot_version(), "(spot) "),
           "tool-version: ltlsynt should report its Spot release, got \"" +
               spot_version().m_version.value_or(spot_version().m_error) +
               "\"");
    expect(starts_with(ganak_version(), "Ganak SHA1: "),
           "tool-version: ganak should report its commit, got \"" +
               ganak_version().m_version.value_or(ganak_version().m_error) +
               "\"");
    expect(starts_with(black_version(), "version "),
           "tool-version: black should report its one version line, got \"" +
               black_version().m_version.value_or(black_version().m_error) +
               "\"");
    expect(
        black_version().m_version.value_or("").find('\n') == std::string::npos,
        "tool-version: black's version should be one line, not its "
        "licence text");
}

// A mode's side reaches ltlsynt. `always m` is out of the system's hands when
// m is a pure mode or an input, and the system's to hold when m is declared an
// output. The scoped guarantee makes m a scope mode as well as a response atom.
TEST(test_mode_declared_as_an_atom_takes_its_side) {
    RealizabilityChecker checker;
    const auto spec =
        [](const std::string& in_atoms, const std::string& out_atoms) {
            return parse_specification_json(R"({
            "assumptions": [],
            "guarantees": [
                {"condition": "true", "condition-type": "continual",
                 "response": "m", "timing": {"type": "Always"}},
                {"condition": "c", "condition-type": "continual",
                 "response": "r", "timing": {"type": "Immediately"},
                 "scope": {"type": "In", "mode": "m"}}
            ],
            "in_atoms": [)" + in_atoms + R"(],
            "out_atoms": [)" + out_atoms + R"(],
            "modes": ["m"]
        })");
        };
    expect(!realizable(checker, spec(R"("c")", R"("r")")),
           "spot-runner: always m must be unrealizable for a pure mode m");
    expect(!realizable(checker, spec(R"("c", "m")", R"("r")")),
           "spot-runner: always m must be unrealizable for an input mode m");
    expect(realizable(checker, spec(R"("c")", R"("r", "m")")),
           "spot-runner: always m must be realizable for an output mode m");
}

// Realizability is monotone in both sides, and the subsumption table answers
// from that rather than from an exec. A wrong answer here is silent, so every
// verdict it produces is checked against the one ltlsynt gives for the same
// query on a fresh checker.
TEST(test_subsumption_agrees_with_ltlsynt) {
    const std::vector<std::string> inputs = {"req"};
    const std::vector<std::string> outputs = {"grant"};
    // `responds` alone is realizable; with `silent` it is not, `silent`
    // demanding grant be withheld forever while `responds` demands it
    // eventually follow a request.
    const std::string responds = "G((req) -> (F(grant)))";
    const std::string silent = "G(!(grant))";
    const std::string always_asks = "G(req)";

    struct Query {
        std::vector<std::string> m_assumptions;
        std::vector<std::string> m_guarantees;
    };
    // Ordered so the later queries stand in a subsuming relation to the
    // earlier ones: a realizable {g0} makes {g0} under more assumptions
    // realizable, and an unrealizable {g0, g1} makes it unrealizable with
    // fewer assumptions.
    const std::vector<Query> queries = {
        {{}, {responds}}, {{always_asks}, {responds}}, {{}, {responds, silent}},
        {{}, {silent}},   {{always_asks}, {silent}},   {{}, {responds}},
    };

    RealizabilityChecker subsuming;
    for (const Query& query : queries) {
        SpecificationSides sides;
        sides.m_assumptions = query.m_assumptions;
        sides.m_guarantees = query.m_guarantees;
        std::string formula;
        for (const std::string& guarantee : query.m_guarantees) {
            formula += formula.empty() ? "(" + guarantee + ")"
                                       : " & (" + guarantee + ")";
        }
        if (!query.m_assumptions.empty()) {
            std::string implication = "(";
            for (const std::string& assumption : query.m_assumptions) {
                if (implication.size() > 1) {
                    implication += " & ";
                }
                implication += "(" + assumption + ")";
            }
            implication += ") -> (";
            implication += formula;
            implication += ")";
            formula = implication;
        }
        const std::optional<bool> with_table =
            subsuming.check_realizability_ltl(formula, inputs, outputs, sides);
        // A fresh checker shares no table and no memo, so this is the tool.
        RealizabilityChecker fresh;
        const std::optional<bool> from_tool =
            fresh.check_realizability_ltl(formula, inputs, outputs);
        expect(with_table == from_tool,
               "spot-runner: the subsumption table disagreed with ltlsynt on " +
                   formula);
    }
    expect(RealizabilityChecker::n_subsumed > 0,
           "spot-runner: the subsumption table should have answered at least "
           "one of these queries without an exec");
}

// The rule pass settles a query that replaces a requirement of a decided one
// with a requirement the rules order, which inclusion never matches. Each
// query below replaces one requirement of the one before it, in the direction
// its verdict carries over: a weaker guarantee under a realizable entry, a
// stronger guarantee or a weaker assumption under an unrealizable one.
TEST(test_rule_subsumption_agrees_with_ltlsynt) {
    const auto requirement = [](const std::string& condition,
                                const std::string& response,
                                const std::string& timing) {
        return R"({"condition": ")" + condition +
               R"(", "condition-type": "continual", "response": ")" + response +
               R"(", "timing": )" + timing + "}";
    };
    const std::string within = R"({"type": "WithinTicks", "ticks": 3})";
    const std::string eventually = R"({"type": "Eventually"})";
    const std::string immediately = R"({"type": "Immediately"})";
    const std::string always = R"({"type": "Always"})";
    const std::string silent = requirement("true", "!grant", always);
    const auto spec = [](const std::vector<std::string>& assumptions,
                         const std::vector<std::string>& guarantees) {
        const auto join = [](const std::vector<std::string>& items) {
            std::string joined;
            for (const std::string& item : items) {
                joined += (joined.empty() ? "" : ", ") + item;
            }
            return joined;
        };
        return parse_specification_json(
            R"({"assumptions": [)" + join(assumptions) +
            R"(], "guarantees": [)" + join(guarantees) +
            R"(], "in_atoms": ["req"], "out_atoms": ["grant"]})");
    };
    const std::vector<Specification> queries = {
        spec({}, {requirement("req", "grant", within)}),
        spec({}, {requirement("req", "grant", eventually)}),
        spec({}, {requirement("req", "grant", within), silent}),
        spec({}, {requirement("req", "grant", immediately), silent}),
        spec({requirement("true", "req", always)},
             {requirement("req", "grant", immediately), silent}),
        spec({requirement("true", "req", eventually)},
             {requirement("req", "grant", immediately), silent}),
    };
    RealizabilityChecker ordering;
    const std::size_t before = RealizabilityChecker::n_rule_subsumed;
    for (const Specification& query : queries) {
        RealizabilityChecker fresh;
        expect(realizable(ordering, query) == realizable(fresh, query),
               "spot-runner: the rule pass disagreed with ltlsynt on " +
                   query.to_ltl());
    }
    expect(RealizabilityChecker::n_rule_subsumed == before + 3,
           "spot-runner: the rule pass should settle the three ordered "
           "replacements without an exec");
}

// With no environment inputs, realizability is satisfiability, and the checker
// asks the satisfiability checker instead of ltlsynt. A wrong answer here is
// silent, so each routed verdict is checked against ltlsynt's on a checker
// with the routing off. The guarantees are those of examples/takeoff, which
// cannot all hold at once; the assumption-carrying queries are realizable
// because the system can falsify an assumption over its own outputs.
TEST(test_input_free_routing_agrees_with_ltlsynt) {
    const auto requirement = [](const std::string& condition,
                                const std::string& response,
                                const std::string& timing) {
        return R"({"condition": ")" + condition +
               R"(", "condition-type": "trigger", "response": ")" + response +
               R"(", "timing": )" + timing + "}";
    };
    const std::string roll = requirement("true", "takeoff_roll",
                                         R"({"type": "ForTicks", "ticks": 5})");
    const std::string lift =
        requirement("true", "!(takeoff_roll) & (lift_off)",
                    R"({"type": "WithinTicks", "ticks": 5})");
    const std::string after = requirement(
        "!takeoff_roll", "lift_off", R"({"type": "AfterTicks", "ticks": 1})");
    const std::string grounded =
        requirement("true", "!lift_off", R"({"type": "Always"})");
    const std::string flies =
        requirement("true", "lift_off", R"({"type": "Always"})");
    const auto spec = [](const std::vector<std::string>& assumptions,
                         const std::vector<std::string>& guarantees,
                         const std::string& in_atoms) {
        const auto join = [](const std::vector<std::string>& items) {
            std::string joined;
            for (const std::string& item : items) {
                joined += (joined.empty() ? "" : ", ") + item;
            }
            return joined;
        };
        return parse_specification_json(
            R"({"assumptions": [)" + join(assumptions) +
            R"(], "guarantees": [)" + join(guarantees) + R"(], "in_atoms": [)" +
            in_atoms + R"(], "out_atoms": ["takeoff_roll", "lift_off"]})");
    };
    struct Query {
        Specification m_specification;
        bool m_realizable = false;
    };
    const std::vector<Query> queries = {
        {spec({}, {roll, lift, after}, ""), false},
        {spec({}, {roll, after}, ""), true},
        {spec({}, {lift, grounded}, ""), false},
        {spec({flies}, {lift, grounded}, ""), true},
        {spec({flies}, {roll, lift, after}, ""), true},
    };
    RealizabilityChecker routed;
    const std::size_t before = RealizabilityChecker::n_satisfiability_routed;
    for (const Query& query : queries) {
        RealizabilityChecker tool;
        tool.set_satisfiability_routing(false);
        const bool from_tool = realizable(tool, query.m_specification);
        expect(realizable(routed, query.m_specification) == from_tool,
               "spot-runner: the satisfiability route disagreed with ltlsynt "
               "on " +
                   query.m_specification.to_ltl());
        expect(from_tool == query.m_realizable,
               "spot-runner: ltlsynt gave an unexpected verdict on " +
                   query.m_specification.to_ltl());
    }
    expect(RealizabilityChecker::n_satisfiability_routed ==
               before + queries.size(),
           "spot-runner: every input-free query should be routed");
    // An atom outside the declared outputs is an input to ltlsynt, so a query
    // naming one is played against an environment and keeps the exec.
    const Specification with_input = spec({}, {roll, lift, after}, "");
    RealizabilityChecker fresh;
    expect(fresh.check_realizability_ltl(with_input.to_ltl() + " & G(iap_wind)",
                                         {}, with_input.m_out_atoms) ==
               std::optional<bool>{false},
           "spot-runner: an undeclared atom should leave the query to ltlsynt");
    const Specification declared_input = spec({}, {roll, after}, R"("wind")");
    expect(realizable(fresh, declared_input),
           "spot-runner: a declared input should leave the query to ltlsynt");
    expect(RealizabilityChecker::n_satisfiability_routed ==
               before + queries.size(),
           "spot-runner: a query with an input should not be routed");
}

namespace controller_reuse {

std::string requirement(const std::string& condition,
                        const std::string& response, std::string_view timing) {
    return R"({"condition": ")" + condition +
           R"(", "condition-type": "continual", "response": ")" + response +
           R"(", "timing": )" + std::string(timing) + "}";
}

constexpr std::string_view k_immediately = R"({"type": "Immediately"})";
constexpr std::string_view k_eventually = R"({"type": "Eventually"})";
constexpr std::string_view k_always = R"({"type": "Always"})";

struct Requirements {
    // A grant answers each request at once, and busy is never raised.
    std::string m_answers = requirement("req", "grant", k_immediately);
    std::string m_idle = requirement("true", "!busy", k_always);
    // Implied by m_answers, and not ordered against it by the rule pass,
    // which compares only the requirements one query replaced in the other.
    std::string m_answers_eventually =
        requirement("req", "grant", k_eventually);
    // At odds with m_answers unless requests never come.
    std::string m_withholds = requirement("true", "!grant", k_always);
    std::string m_asks_eventually = requirement("true", "req", k_eventually);
    std::string m_never_asks = requirement("true", "!req", k_always);
};

Specification spec(const std::vector<std::string>& assumptions,
                   const std::vector<std::string>& guarantees) {
    const auto join = [](const std::vector<std::string>& items) {
        std::string joined;
        for (const std::string& item : items) {
            joined += (joined.empty() ? "" : ", ") + item;
        }
        return joined;
    };
    return parse_specification_json(
        R"({"assumptions": [)" + join(assumptions) + R"(], "guarantees": [)" +
        join(guarantees) +
        R"(], "in_atoms": ["req"], "out_atoms": ["grant", "busy"]})");
}

// Each query against a checker whose store is open to small specifications,
// and against a fresh checker, which is ltlsynt alone. Returns the ltlsynt
// execs the storing checker made.
std::size_t expect_agrees(RealizabilityChecker& storing,
                          const Specification& query, const std::string& what) {
    RealizabilityChecker fresh;
    const bool from_tool = realizable(fresh, query);
    const std::size_t before = RealizabilityChecker::n_cache_misses;
    expect(realizable(storing, query) == from_tool,
           "spot-runner: the controller store disagreed with ltlsynt on " +
               what + ": " + query.to_ltl());
    return RealizabilityChecker::n_cache_misses - before;
}

}  // namespace controller_reuse

// The store's three claims in order: a child adding an implied guarantee is
// answered by its parent's controller, checking only that guarantee; the same
// controller still passes its own guarantees once the assumption it was built
// under is dropped; and a guarantee it does not meet sends the query on to
// ltlsynt, which finds it unrealizable.
TEST(test_controller_reuse_agrees_with_ltlsynt) {
    using controller_reuse::expect_agrees;
    using controller_reuse::spec;
    const controller_reuse::Requirements req;
    RealizabilityChecker storing;
    storing.set_controller_reuse_min_guarantees(1);
    const std::size_t stored = ControllerReuseStats::n_stored;
    const std::size_t hits = ControllerReuseStats::n_hits;
    const std::size_t checked = ControllerReuseStats::n_guarantees_checked;
    std::size_t execs = 0;

    execs += expect_agrees(
        storing, spec({req.m_asks_eventually}, {req.m_answers, req.m_idle}),
        "the parent");
    expect(ControllerReuseStats::n_stored == stored + 1,
           "spot-runner: a realizable query's controller should be stored");

    execs += expect_agrees(
        storing,
        spec({req.m_asks_eventually},
             {req.m_answers, req.m_idle, req.m_answers_eventually}),
        "a child adding an implied guarantee");
    expect(ControllerReuseStats::n_hits == hits + 1,
           "spot-runner: the parent's controller should answer the child");
    expect(ControllerReuseStats::n_guarantees_checked == checked + 1,
           "spot-runner: under equal assumptions only the new guarantee "
           "should be checked");
    expect(ControllerReuseStats::n_stored == stored + 1,
           "spot-runner: a query a controller answered stores no new one");

    execs += expect_agrees(
        storing,
        spec({}, {req.m_answers, req.m_idle, req.m_answers_eventually}),
        "the child without its assumption");
    expect(ControllerReuseStats::n_hits == hits + 2,
           "spot-runner: the controller should pass its own guarantees "
           "without the assumption it never needed");
    expect(ControllerReuseStats::n_guarantees_checked == checked + 4,
           "spot-runner: under other assumptions every guarantee should be "
           "checked");

    execs += expect_agrees(
        storing, spec({}, {req.m_answers, req.m_idle, req.m_withholds}),
        "a guarantee the controller breaks");
    expect(ControllerReuseStats::n_hits == hits + 2,
           "spot-runner: a failed check must not answer the query");
    expect(execs == 2,
           "spot-runner: ltlsynt should run on the parent and on the query "
           "no controller answered, and nowhere else");
}

// A screened input query of 5 ms is below a 1 h gate, so the store stays
// shut: nothing is stored, the child that the parent's controller would answer
// goes to ltlsynt, and each turned-away query is counted.
TEST(test_controller_reuse_gated_on_screen_time) {
    using controller_reuse::expect_agrees;
    using controller_reuse::spec;
    const controller_reuse::Requirements req;
    RealizabilityChecker storing;
    storing.set_controller_reuse_min_guarantees(1);
    storing.set_controller_reuse_min_screen(std::chrono::hours(1));
    struct ScopedScreen {
        std::int64_t m_previous = BudgetScreen::observed_ms;
        ScopedScreen() { BudgetScreen::observed_ms = 5; }
        ScopedScreen(const ScopedScreen&) = delete;
        ScopedScreen& operator=(const ScopedScreen&) = delete;
        ScopedScreen(ScopedScreen&&) = delete;
        ScopedScreen& operator=(ScopedScreen&&) = delete;
        ~ScopedScreen() { BudgetScreen::observed_ms = m_previous; }
    };
    const ScopedScreen screen;
    const std::size_t stored = ControllerReuseStats::n_stored;
    const std::size_t hits = ControllerReuseStats::n_hits;
    const std::size_t gated = ControllerReuseStats::n_gated;
    std::size_t execs = 0;
    execs += expect_agrees(
        storing, spec({req.m_asks_eventually}, {req.m_answers, req.m_idle}),
        "the parent, gated");
    execs += expect_agrees(
        storing,
        spec({req.m_asks_eventually},
             {req.m_answers, req.m_idle, req.m_answers_eventually}),
        "the child, gated");
    expect(ControllerReuseStats::n_stored == stored &&
               ControllerReuseStats::n_hits == hits,
           "spot-runner: a shut gate should neither store nor try a "
           "controller");
    expect(ControllerReuseStats::n_gated == gated + 2,
           "spot-runner: both queries should be counted as gated");
    expect(execs == 2, "spot-runner: ltlsynt should decide both queries");
}

// A controller that relies on its assumption: never asked, it never grants.
// Without the assumption the query is unrealizable, and the check, which
// cannot lean on the assumption either, must fail rather than answer it.
TEST(test_controller_reuse_never_answers_unrealizable) {
    using controller_reuse::expect_agrees;
    using controller_reuse::spec;
    const controller_reuse::Requirements req;
    RealizabilityChecker storing;
    storing.set_controller_reuse_min_guarantees(1);
    const std::size_t attempts = ControllerReuseStats::n_attempts;
    const std::size_t hits = ControllerReuseStats::n_hits;
    expect_agrees(
        storing,
        spec({req.m_never_asks}, {req.m_answers, req.m_withholds, req.m_idle}),
        "the guarded parent");
    expect_agrees(storing, spec({}, {req.m_answers, req.m_withholds}),
                  "the parent without its guard");
    expect(ControllerReuseStats::n_attempts == attempts + 1 &&
               ControllerReuseStats::n_hits == hits,
           "spot-runner: the guarded controller should be tried and refused");
}

// Below the gate the store is never consulted and nothing joins it, so small
// specifications run exactly as they did before it.
TEST(test_controller_reuse_gate_skips_small_queries) {
    using controller_reuse::spec;
    const controller_reuse::Requirements req;
    RealizabilityChecker checker;
    const std::size_t stored = ControllerReuseStats::n_stored;
    const std::size_t attempts = ControllerReuseStats::n_attempts;
    realizable(checker, spec({}, {req.m_answers, req.m_idle}));
    realizable(checker,
               spec({}, {req.m_answers, req.m_idle, req.m_answers_eventually}));
    expect(ControllerReuseStats::n_stored == stored &&
               ControllerReuseStats::n_attempts == attempts,
           "spot-runner: a query under ten guarantees should neither store "
           "nor try a controller");
}

// SPOT 2.15.1 and 2.16.1's ltl2tgba exit 2 with "print_hoa(): automaton is
// complete but prop_complete()==false" on formulae that reduce to a tautology.
// 2.16.3 prints the universal automaton itself, and so does ltlf2dfa, which
// the counting path runs now. The wrapper must return a universal automaton
// either way rather than re-raise the exit as a scoring error, so a
// genuinely-true formula never counts against the run's scoring-failure
// tolerance.
TEST(test_tautology_yields_universal_automaton) {
    // Minimal known trigger; ltlfilt simplifies it to 1.
    const std::string tautology = "G((a & !((b & !c) -> d)) -> b)";
    const std::size_t before = Ltl2tgbaStats::n_tautology_substitutions;
    std::string hoa;
    try {
        hoa = run_ltlf2dfa_for_counting(tautology);
    } catch (const std::exception& e) {
        fail(std::string("run_ltlf2dfa_for_counting threw on a tautology "
                         "instead of returning the universal automaton: ") +
             e.what());
        return;
    }
    expect(hoa.find("AP: 0") != std::string::npos &&
               hoa.find(" complete") != std::string::npos,
           "spot-runner: a tautology should yield a universal automaton");
    expect(Ltl2tgbaStats::n_tautology_substitutions == before,
           "spot-runner: the pinned ltlf2dfa prints a tautology's automaton "
           "itself, so nothing should be substituted");
    expect(run_ltlf2dfa_for_counting(tautology) == hoa,
           "spot-runner: a tautology should yield the same automaton on "
           "every call");
}

// The exit-2 bug no longer fires on the pinned SPOT, so the matcher that
// catches it on an older one is checked on the output it printed.
TEST(test_tautology_print_error_is_recognised) {
    ProcessResult bug;
    bug.m_exit_code = 2;
    bug.m_output =
        "ltl2tgba: print_hoa(): automaton is complete but "
        "prop_complete()==false\n";
    expect(spot_internal::is_tautology_print_error(bug),
           "spot-runner: the 2.16.1 tautology exit should be recognised");
    ProcessResult other = bug;
    other.m_output = "ltl2tgba: syntax error\n";
    expect(!spot_internal::is_tautology_print_error(other),
           "spot-runner: another exit-2 error is not the tautology bug");
    ProcessResult clean = bug;
    clean.m_exit_code = 0;
    expect(!spot_internal::is_tautology_print_error(clean),
           "spot-runner: a clean exit is not the tautology bug");
}

TEST(test_realizable_eventually) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::eventually(), "G((p) -> (F(q)))");
    expect(realizable(checker, Specification({}, {req}, {"p"}, {"q"})),
           "spot-runner: G(p -> Fq) should be realisable");
}

TEST(test_realizable_immediately) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::immediately(), "G((p) -> (q))");
    expect(realizable(checker, Specification({}, {req}, {"p"}, {"q"})),
           "spot-runner: G(p -> q) should be realisable");
}

TEST(test_unrealizable_immediately) {
    RealizabilityChecker checker;
    const Requirement req = make_req("true", "false", timing::immediately(),
                                     "G((true) -> (false))");
    expect(!realizable(checker, Specification({}, {req}, {}, {})),
           "spot-runner: G(true -> false) should be unrealisable");
}

// SPOT 2.15.1's ltlsynt answered this UNREALIZABLE under its default
// decomposition (Spot issue #651, fixed in 2.16); v := e realizes it.
TEST(test_decomposition_keeps_realizable_verdict) {
    RealizabilityChecker checker;
    expect(checker.check_realizability_ltl("GF l -> (X(l | !l) & (v <-> e))",
                                           {"e", "l"},
                                           {"v"}) == std::optional<bool>{true},
           "spot-runner: GF l -> (X(l | !l) & (v <-> e)) should be "
           "realisable");
}

// A 1 ms decompose budget cuts every first attempt, so each query below is
// decided by the re-ask without decomposition, and must agree with ltlsynt's
// usual answer.
TEST(test_decompose_reask_keeps_verdicts) {
    struct ScopedBudget {
        ScopedBudget() {
            RealizabilityChecker::set_decompose_budget(
                std::chrono::milliseconds(1));
        }
        ScopedBudget(const ScopedBudget&) = delete;
        ScopedBudget& operator=(const ScopedBudget&) = delete;
        ScopedBudget(ScopedBudget&&) = delete;
        ScopedBudget& operator=(ScopedBudget&&) = delete;
        ~ScopedBudget() {
            RealizabilityChecker::set_decompose_budget(
                std::chrono::milliseconds(0));
        }
    };
    const ScopedLtlsyntTimeout timeout(std::chrono::milliseconds(10'000));
    const ScopedBudget budget;
    const std::size_t before = RealizabilityChecker::n_decompose_reasks;
    RealizabilityChecker checker;
    expect(checker.check_realizability_ltl("GF l -> (X(l | !l) & (v <-> e))",
                                           {"e", "l"},
                                           {"v"}) == std::optional<bool>{true},
           "spot-runner: the re-ask should find v := e");
    expect(checker.check_realizability_ltl("G(v <-> X e)", {"e"}, {"v"}) ==
               std::optional<bool>{false},
           "spot-runner: the re-ask should find G(v <-> X e) unrealisable");
    expect(RealizabilityChecker::n_decompose_reasks == before + 2,
           "spot-runner: a 1 ms budget should re-ask both queries");
}

TEST(test_realizable_next_timepoint) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::next_timepoint(), "G((p) -> (X(q)))");
    expect(realizable(checker, Specification({}, {req}, {"p"}, {"q"})),
           "spot-runner: G(p -> Xq) should be realisable");
}

TEST(test_realizable_within_ticks) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::within_ticks(2), "G((p) -> ((q) | X(q)))");
    expect(realizable(checker, Specification({}, {req}, {"p"}, {"q"})),
           "spot-runner: G(p -> q | Xq) should be realisable");
}

TEST(test_realizable_for_ticks) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::for_ticks(2), "G((p) -> ((q) & X(q)))");
    expect(realizable(checker, Specification({}, {req}, {"p"}, {"q"})),
           "spot-runner: G(p -> q & Xq) should be realisable");
}

TEST(test_realizable_with_assumption) {
    RealizabilityChecker checker;
    // Assumption: p persists once set (environment constraint)
    const Requirement assumption =
        make_req("p", "p", timing::next_timepoint(), "G((p) -> (X(p)))");
    // Guarantee: when p holds, q must hold
    const Requirement guarantee =
        make_req("p", "q", timing::immediately(), "G((p) -> (q))");
    expect(realizable(checker,
                      Specification({assumption}, {guarantee}, {"p"}, {"q"})),
           "spot-runner: G(p->Xp) -> G(p->q) should be realizable");
}

TEST(test_assumption_enables_joint_realizability) {
    RealizabilityChecker checker;
    // These two guarantees are jointly unrealizable on their own
    const Requirement guarantee1 =
        make_req("a", "b", timing::next_timepoint(), "G((a) -> (X(b)))");
    const Requirement guarantee2 =
        make_req("a", "!b", timing::next_timepoint(), "G((a) -> (X(!b)))");
    expect(!realizable(checker, Specification({}, {guarantee1, guarantee2},
                                              {"a"}, {"b"})),
           "spot-runner: G(a->Xb) & G(a->X!b) should be unrealizable without "
           "assumption");
    // Assumption G(!a): environment never sets a — makes both guarantees
    // vacuously true
    const Requirement assum =
        make_req("true", "!a", timing::immediately(), "G((true) -> (!a))");
    expect(realizable(checker, Specification({assum}, {guarantee1, guarantee2},
                                             {"a"}, {"b"})),
           "spot-runner: G(!a) -> (G(a->Xb) & G(a->X!b)) should be realizable");
}

TEST(test_individually_realizable_but_jointly_unrealizable) {
    RealizabilityChecker checker;
    // Req1: G(a -> X b)
    const Requirement req1 =
        make_req("a", "b", timing::next_timepoint(), "G((a) -> (X(b)))");
    // Req2: G(a -> X !b)
    const Requirement req2 =
        make_req("a", "!b", timing::next_timepoint(), "G((a) -> (X(!b)))");

    // Each is realizable alone
    expect(realizable(checker, Specification({}, {req1}, {"a"}, {"b"})),
           "spot-runner: G(a -> X b) should be realizable");
    expect(realizable(checker, Specification({}, {req2}, {"a"}, {"b"})),
           "spot-runner: G(a -> X !b) should be realizable");
    // Together, not realizable
    expect(!realizable(checker, Specification({}, {req1, req2}, {"a"}, {"b"})),
           "spot-runner: G(a -> X b) & G(a -> X !b) should be unrealizable");
}

// A timeout is undecided, not unrealizable, and the undecided outcome is
// memoised: ltlsynt is deterministic, so a formula that blows the budget blows
// it every time and the exec is worth paying once. A 1 ms budget cannot
// outlast even ltlsynt's process startup, so the first call times out whatever
// the host; the second is served from the cache, which is why lifting the
// budget afterwards does not change the answer.
TEST(test_timeout_is_undecided_and_cached) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::immediately(), "G((p) -> (q))");
    const Specification spec({}, {req}, {"p"}, {"q"});
    const std::size_t before = RealizabilityChecker::n_timeouts;
    {
        const ScopedLtlsyntTimeout timeout(std::chrono::milliseconds(1));
        expect(!checker.check_realizability(spec).has_value(),
               "spot-runner: a timed-out query should report undecided rather "
               "than unrealizable");
    }
    expect(RealizabilityChecker::n_timeouts == before + 1,
           "spot-runner: a timed-out query should be tallied");
    expect(!checker.check_realizability(spec).has_value(),
           "spot-runner: the undecided outcome should be memoised");
    expect(RealizabilityChecker::n_timeouts == before + 1,
           "spot-runner: a memoised timeout should not re-run ltlsynt");
    // A fresh checker has its own cache, so the query is decided there: what
    // is cached is one checker's non-answer, not a fact about the formula.
    RealizabilityChecker uncached;
    expect(realizable(uncached, spec),
           "spot-runner: the formula itself is realizable once a workable "
           "budget is allowed");
}

// A cancelled query answers nothing, so it must leave nothing behind: not an
// undecided memo entry, as a timeout does, and not a row in the subsumption
// table. The same checker then asks it for real and gets a verdict.
TEST(test_cancelled_query_is_not_cached) {
    RealizabilityChecker checker;
    const Requirement req =
        make_req("p", "q", timing::immediately(), "G((p) -> (q))");
    const Specification spec({}, {req}, {"p"}, {"q"});
    const std::size_t timeouts = RealizabilityChecker::n_timeouts;
    bool raised = false;
    {
        const std::atomic<bool> cancel{true};
        const ExecCancelScope scope(cancel);
        try {
            (void)checker.check_realizability(spec);
        } catch (const ExecCancelled&) {
            raised = true;
        }
    }
    expect(raised, "spot-runner: a cancelled query should raise");
    expect(RealizabilityChecker::n_timeouts == timeouts,
           "spot-runner: a cancelled query is not a timeout");
    const std::size_t hits = RealizabilityChecker::n_cache_hits;
    const std::size_t subsumed = RealizabilityChecker::n_subsumed;
    const std::size_t misses = RealizabilityChecker::n_cache_misses;
    expect(realizable(checker, spec),
           "spot-runner: the query should be decided once asked uncancelled");
    expect(RealizabilityChecker::n_cache_hits == hits &&
               RealizabilityChecker::n_subsumed == subsumed &&
               RealizabilityChecker::n_cache_misses == misses + 1,
           "spot-runner: the uncancelled ask should run ltlsynt, finding "
           "nothing the cancelled one left");
}

// The counting path's abandonment is memoised the same way, and re-raised as
// the identical error, so a formula whose determinization blows up costs one
// exec per run rather than one per occurrence.
TEST(test_ltl2tgba_timeout_is_cached) {
    // Unique to this test: the cache is process-wide and this poisons the key.
    const std::string formula = "G((a1 & b1) -> X(c1 | d1))";
    const std::size_t before = Ltl2tgbaStats::n_timeouts;
    {
        const ScopedLtl2tgbaTimeout timeout(std::chrono::milliseconds(1));
        expect(!counting_succeeds(formula),
               "spot-runner: a timed-out determinization should raise");
    }
    expect(Ltl2tgbaStats::n_timeouts == before + 1,
           "spot-runner: a timed-out determinization should be tallied");
    expect(!counting_succeeds(formula),
           "spot-runner: the abandonment should be memoised and re-raised");
    expect(Ltl2tgbaStats::n_timeouts == before + 1,
           "spot-runner: a memoised abandonment should not re-run ltl2tgba");
}

// The name rules are asymmetric because the two SPOT failures are. Uppercase
// breaks `ltlsynt --ins` matching alone, and the engine passes `--ins` only,
// so it costs an input its side of the partition and leaves outputs untouched.
// The leading-operator rule holds on both sides, since it is a parse.
TEST(test_atom_names_accept_safe_names) {
    const std::optional<std::string> unsafe =
        runner::first_unsafe_atom_name({"r0", "iap_state_nominal", "f_a", "x1"},
                                       {"STATE_FAULT", "System", "G0", "F1"});
    expect(!unsafe.has_value(),
           "atom-names: uppercase outputs and digit-suffixed operator letters "
           "are safe");
}

TEST(test_atom_names_reject_uppercase_input) {
    const std::optional<std::string> unsafe =
        runner::first_unsafe_atom_name({"a_in", "A_in"}, {"b"});
    expect(unsafe.has_value(), "atom-names: an uppercase input is rejected");
    expect(unsafe.value_or("").find("A_in") != std::string::npos,
           "atom-names: the message names the offending input");
}

TEST(test_atom_names_reject_operator_lead) {
    const std::optional<std::string> as_input =
        runner::first_unsafe_atom_name({"fail", "Gate"}, {"b"});
    expect(as_input.has_value(),
           "atom-names: an input reading as G(ate) is rejected");
    const std::optional<std::string> as_output =
        runner::first_unsafe_atom_name({"a"}, {"X_state"});
    expect(as_output.has_value(),
           "atom-names: an output reading as X(_state) is rejected");
}

TEST(test_atom_names_reject_empty_name) {
    const std::optional<std::string> unsafe =
        runner::first_unsafe_atom_name({"a", ""}, {"b"});
    expect(unsafe.has_value(), "atom-names: an empty name is rejected");
}

// The ids of @p lhs missing from @p rhs, both sorted.
std::size_t count_missing(const std::vector<int>& lhs,
                          const std::vector<int>& rhs) {
    std::vector<int> out;
    std::set_difference(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                        std::back_inserter(out));
    return out.size();
}

struct IndexedEntry {
    std::vector<int> assumptions;
    std::vector<int> guarantees;
    bool realizable = false;
};

// What the subsumption pass can accept: a realizable entry holding every
// query guarantee, or an unrealizable one holding every query assumption.
bool may_subsume(const IndexedEntry& entry, const std::vector<int>& assumptions,
                 const std::vector<int>& guarantees) {
    return entry.realizable
               ? count_missing(guarantees, entry.guarantees) == 0
               : count_missing(assumptions, entry.assumptions) == 0;
}

// What the rule pass can accept: within four ids of the query each way.
bool is_near(const IndexedEntry& entry, const std::vector<int>& assumptions,
             const std::vector<int>& guarantees) {
    return count_missing(assumptions, entry.assumptions) <= 4 &&
           count_missing(entry.assumptions, assumptions) <= 4 &&
           count_missing(guarantees, entry.guarantees) <= 4 &&
           count_missing(entry.guarantees, guarantees) <= 4;
}

TEST(test_decided_index_matches_a_full_scan) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed case set
    std::mt19937 rng(7);
    // A sorted id set: mostly the first few ids, which every set shares as
    // the unmutated conjuncts of one original do, plus a few drawn from 200,
    // past the 64 a signature tells apart.
    const auto random_ids = [&rng] {
        std::vector<int> ids;
        for (int core = 0; core < 6; ++core) {
            if (rng() % 5 != 0) {
                ids.push_back(core);
            }
        }
        const std::size_t extra = rng() % 5;
        for (std::size_t idx = 0; idx < extra; ++idx) {
            ids.push_back(static_cast<int>(rng() % 200));
        }
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        return ids;
    };
    DecidedIndex index;
    std::vector<IndexedEntry> entries;
    expect(index.subsumption_candidates({}, {}).empty() &&
               index.near_candidates({1}, {2}, 4).empty(),
           "decided-index: an empty index has no candidates");
    // 300 entries end part-way through a 64-entry word.
    for (int added = 0; added < 300; ++added) {
        std::vector<int> assumptions = random_ids();
        std::vector<int> guarantees = random_ids();
        const bool decided_realizable = rng() % 2 == 0;
        IndexedEntry entry{std::move(assumptions), std::move(guarantees),
                           decided_realizable};
        index.add(entry.assumptions, entry.guarantees, entry.realizable);
        entries.push_back(std::move(entry));
    }
    expect(index.size() == entries.size(), "decided-index: size counts adds");
    std::size_t n_subsumed = 0;
    std::size_t n_near = 0;
    for (int query = 0; query < 400; ++query) {
        const std::vector<int> assumptions = random_ids();
        std::vector<int> guarantees = random_ids();
        if (query % 4 == 0) {
            // An id no entry holds, past every row.
            guarantees.push_back(1000);
        }
        std::vector<std::size_t> subsumed;
        std::vector<std::size_t> near;
        for (std::size_t idx = 0; idx < entries.size(); ++idx) {
            if (may_subsume(entries[idx], assumptions, guarantees)) {
                subsumed.push_back(idx);
            }
            if (is_near(entries[idx], assumptions, guarantees)) {
                near.push_back(idx);
            }
        }
        n_subsumed += subsumed.size();
        n_near += near.size();
        expect(
            index.subsumption_candidates(assumptions, guarantees) == subsumed,
            "decided-index: subsumption candidates are the entries "
            "holding the query's side, in order");
        expect(index.near_candidates(assumptions, guarantees, 4) == near,
               "decided-index: near candidates are the entries within four "
               "ids each way, in order");
    }
    // Both predicates are exercised, and neither passes everything.
    expect(n_subsumed > 0 && n_subsumed < 400 * entries.size(),
           "decided-index: the subsumption cases are mixed");
    expect(n_near > 0 && n_near < 400 * entries.size(),
           "decided-index: the near cases are mixed");
}

}  // namespace
