#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "psp/ordered_language.hpp"
#include "psp/specification.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/spot_internal.hpp"
#include "runner/symbolic.hpp"
#include "serialisation.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "symbolic";

using symbolic::Conjunct;

// The backend on for one test, and ltlsynt alone again afterwards, so every
// later suite in the process runs as it always has.
class BackendOn {
   public:
    explicit BackendOn(bool shadow) {
        RealizabilityChecker::set_symbolic_backend(true, shadow);
    }
    ~BackendOn() { RealizabilityChecker::set_symbolic_backend(false, false); }
    BackendOn(const BackendOn&) = delete;
    BackendOn& operator=(const BackendOn&) = delete;
    BackendOn(BackendOn&&) = delete;
    BackendOn& operator=(BackendOn&&) = delete;
};

// An ltlsynt budget for one test, restored afterwards.
class LtlsyntBudget {
   public:
    explicit LtlsyntBudget(std::chrono::milliseconds budget)
        : m_previous(spot_internal::ltlsynt_timeout_ms()) {
        RealizabilityChecker::set_timeout(budget);
    }
    ~LtlsyntBudget() {
        RealizabilityChecker::set_timeout(
            std::chrono::milliseconds(m_previous));
    }
    LtlsyntBudget(const LtlsyntBudget&) = delete;
    LtlsyntBudget& operator=(const LtlsyntBudget&) = delete;
    LtlsyntBudget(LtlsyntBudget&&) = delete;
    LtlsyntBudget& operator=(LtlsyntBudget&&) = delete;

   private:
    std::int64_t m_previous;
};

ProcessResult result_of(int exit_code, const std::string& output,
                        bool timed_out = false) {
    ProcessResult result;
    result.m_exit_code = exit_code;
    result.m_output = output;
    result.m_timed_out = timed_out;
    return result;
}

std::string roles_string(const std::vector<Conjunct>& roles) {
    std::string out;
    for (const Conjunct& conjunct : roles) {
        out += std::string(1, conjunct.m_role) + ":" + conjunct.m_ltl + ";";
    }
    return out;
}

std::vector<Conjunct> tlsf_roles_of(const tlsf::Specification& spec) {
    const std::optional<std::vector<Conjunct>> roles =
        symbolic::roles_of(tlsf::specification_sides(spec));
    if (!roles.has_value()) {
        fail("symbolic: TLSF sides have no roles");
    }
    return *roles;
}

std::size_t count_role(const std::vector<Conjunct>& roles, char role) {
    return static_cast<std::size_t>(std::count_if(
        roles.begin(), roles.end(),
        [role](const Conjunct& each) { return each.m_role == role; }));
}

std::string conj_of(const std::vector<Conjunct>& roles, char role) {
    std::string out;
    for (const Conjunct& conjunct : roles) {
        if (conjunct.m_role == role) {
            out += (out.empty() ? "(" : " & (") + conjunct.m_ltl + ")";
        }
    }
    return out.empty() ? "true" : out;
}

// The formula symgame solves, `!(&H) | ((&O) & ((&A) -> (&G)))`.
std::string role_formula(const std::vector<Conjunct>& roles) {
    return "!(" + conj_of(roles, 'H') + ") | ((" + conj_of(roles, 'O') +
           ") & ((" + conj_of(roles, 'A') + ") -> (" + conj_of(roles, 'G') +
           ")))";
}

std::vector<std::filesystem::path> corpus(const std::string& file_name) {
    std::vector<std::filesystem::path> paths;
    for (const auto& entry :
         std::filesystem::directory_iterator(PEREDUR_EXAMPLES_DIR)) {
        const std::filesystem::path path = entry.path() / file_name;
        if (std::filesystem::exists(path)) {
            paths.push_back(path);
        }
    }
    std::sort(paths.begin(), paths.end());
    expect(!paths.empty(),
           "symbolic: the corpus holds " + file_name + " files");
    return paths;
}

tlsf::Specification read_tlsf(const std::filesystem::path& path) {
    // istreambuf_iterator trips GCC 13's -Wnull-dereference at -O3.
    const std::ifstream stream(path);
    std::ostringstream text;
    text << stream.rdbuf();
    return tlsf::parse(text.str());
}

// Moore lowers as Mealy does once its inputs are delayed, roles_of reading
// only strictness, which test_moore_takes_the_mealy_roles_of_the_delayed_spec
// checks; repeating the corpus under Moore doubled the lowering check's time.
constexpr std::array<tlsf::Semantics, 2> k_semantics = {
    tlsf::Semantics::MealyStandard, tlsf::Semantics::MealyStrict};

// Specifications whose lowering check costs seconds on a debug build:
// full-arbiter ran into ltlfilt's 10 s budget, which ltl_equivalent reads as
// equivalent, so it proved nothing; amba took 6-10 s, prioritized-arbiter 4.2 s
// and humanoid-741 2.5 s per semantics, against 0.5 s at most for the rest.
bool lowering_check_too_slow(const std::filesystem::path& path) {
    const std::string name = path.parent_path().filename().string();
    return name == "full-arbiter" || name == "amba" ||
           name == "prioritized-arbiter" || name == "humanoid-741";
}

// ventilator-controller took 65 s of the shadow check's 70 s, nearly all of
// it in ltlsynt.
bool shadow_check_too_slow(const std::filesystem::path& path) {
    return path.parent_path().filename().string() == "ventilator-controller";
}

}  // namespace

TEST(test_read_outcome_reads_verdicts) {
    const symbolic::Outcome yes =
        symbolic::read_outcome(result_of(0, "REALIZABLE\n"), 3);
    expect(yes.m_verdict == std::optional<bool>(true) && !yes.m_declined &&
               !yes.m_error,
           "symbolic: REALIZABLE reads as true");
    const symbolic::Outcome refused =
        symbolic::read_outcome(result_of(0, "UNREALIZABLE\n"), 3);
    expect(refused.m_verdict == std::optional<bool>(false) && !refused.m_error,
           "symbolic: UNREALIZABLE reads as false");
}

TEST(test_read_outcome_reads_declines) {
    const symbolic::Outcome named = symbolic::read_outcome(
        result_of(2, "UNSUPPORTED 2 acceptance is neither safety nor Buchi\n"),
        3);
    expect(named.m_declined && named.m_declined_index == std::size_t{2} &&
               !named.m_verdict.has_value() && !named.m_error,
           "symbolic: a decline names its conjunct");
    const symbolic::Outcome unnamed =
        symbolic::read_outcome(result_of(2, "UNSUPPORTED -1 whole query\n"), 3);
    expect(unnamed.m_declined && !unnamed.m_declined_index.has_value(),
           "symbolic: a decline at -1 names no conjunct");
    const symbolic::Outcome out_of_range =
        symbolic::read_outcome(result_of(2, "UNSUPPORTED 3 reason\n"), 3);
    expect(out_of_range.m_declined && !out_of_range.m_declined_index,
           "symbolic: an index past the query names no conjunct");
    const symbolic::Outcome junk =
        symbolic::read_outcome(result_of(2, "UNSUPPORTED x1 reason\n"), 3);
    expect(junk.m_declined && !junk.m_declined_index,
           "symbolic: an unreadable index names no conjunct");
}

TEST(test_read_outcome_never_reads_errors_as_verdicts) {
    const std::vector<ProcessResult> errors = {
        result_of(0, "REALIZABLE"),  // no newline
        result_of(0, "REALIZABLE\nmore\n"),
        result_of(1, "REALIZABLE\n"),       // malformed query
        result_of(3, ""),                   // BuDDy error
        result_of(-6, ""),                  // killed by a signal
        result_of(0, "UNSUPPORTED 0 x\n"),  // decline with the wrong status
        result_of(2, "REALIZABLE\n"),
    };
    for (const ProcessResult& error : errors) {
        const symbolic::Outcome outcome = symbolic::read_outcome(error, 3);
        expect(outcome.m_error && !outcome.m_verdict.has_value() &&
                   !outcome.m_declined,
               "symbolic: '" + error.m_output + "' with status " +
                   std::to_string(error.m_exit_code) + " is an error");
    }
    const symbolic::Outcome timed_out =
        symbolic::read_outcome(result_of(-1, "", true), 3);
    expect(!timed_out.m_error && !timed_out.m_verdict && !timed_out.m_declined,
           "symbolic: a timeout is neither a verdict nor an error");
}

TEST(test_fretish_sides_lower_as_assumptions_then_guarantees) {
    SpecificationSides sides;
    sides.m_assumptions = {"G(a)", "F(b)"};
    sides.m_guarantees = {"G(c -> d)"};
    const auto roles = symbolic::roles_of(sides);
    expect(roles.has_value() &&
               roles_string(*roles) == "A:G(a);A:F(b);G:G(c -> d);",
           "symbolic: FRETISH sides are A then G");
}

TEST(test_roles_of_refuses_unknown_shapes) {
    expect(!symbolic::roles_of(SpecificationSides{}).has_value(),
           "symbolic: empty sides have no roles");
    SpecificationSides tagged;
    tagged.m_guarantees = {std::string("g2\x1f") + "G(c)"};
    expect(!symbolic::roles_of(tagged).has_value(),
           "symbolic: a tag under an empty scope has no roles");
    SpecificationSides unknown_scope;
    unknown_scope.m_guarantees = {std::string("g2\x1f") + "G(c)"};
    unknown_scope.m_scope = "tlsf9";
    expect(!symbolic::roles_of(unknown_scope).has_value(),
           "symbolic: an unknown scope has no roles");
    SpecificationSides untagged = unknown_scope;
    untagged.m_scope = "tlsf0";
    untagged.m_guarantees = {"G(c)"};
    expect(!symbolic::roles_of(untagged).has_value(),
           "symbolic: an untagged TLSF conjunct has no roles");
    SpecificationSides wrong_side = untagged;
    wrong_side.m_guarantees = {std::string("a2\x1f") + "G(c)"};
    expect(!symbolic::roles_of(wrong_side).has_value(),
           "symbolic: an assumption tag on the guarantee side has no roles");
    SpecificationSides bad_section = untagged;
    bad_section.m_guarantees = {std::string("g3\x1f") + "G(c)"};
    expect(!symbolic::roles_of(bad_section).has_value(),
           "symbolic: a section index past 2 has no roles");
}

TEST(test_psp_sides_take_the_fretish_roles) {
    SpecificationSides sides;
    sides.m_assumptions = {"G(a)"};
    sides.m_guarantees = {"G(b)", "F(c)"};
    sides.m_scope = SpecificationSides::k_psp_scope;
    const std::optional<std::vector<Conjunct>> roles =
        symbolic::roles_of(sides);
    expect(roles.has_value() && roles->size() == 3,
           "symbolic: PSP sides have roles");
    expect(roles.has_value() && (*roles)[0].m_role == 'A' &&
               (*roles)[1].m_role == 'G' && (*roles)[2].m_role == 'G',
           "symbolic: PSP sides are assumptions then guarantees");
}

TEST(test_tlsf_sections_take_their_roles) {
    const std::string body =
        "INPUTS { e; } OUTPUTS { v; }\n"
        "INITIALLY { e; } PRESET { v; } REQUIRE { e -> X e; }\n"
        "ASSUME { G F e; } ASSERT { v -> e; } GUARANTEE { G F v; }";
    const std::vector<Conjunct> standard = tlsf_roles_of(parse_main(body));
    const std::string standard_roles = roles_string(standard);
    expect(count_role(standard, 'H') == 1 && count_role(standard, 'O') == 1 &&
               count_role(standard, 'A') == 2 && count_role(standard, 'G') == 2,
           "symbolic: standard TLSF is one H, one O, two A, two G: " +
               standard_roles);
    const std::vector<Conjunct> strict =
        tlsf_roles_of(parse_main(body, "Mealy,Strict"));
    const std::string strict_roles = roles_string(strict);
    expect(count_role(strict, 'O') == 2 && count_role(strict, 'G') == 1 &&
               strict_roles.find(" W ") != std::string::npos,
           "symbolic: strict ASSERT is an O weak-until: " + strict_roles);
}

// Under Moore semantics the sides carry the inputs delayed, as to_game_ltl()
// does, so a Moore spec takes the Mealy roles of its delayed text.
TEST(test_moore_takes_the_mealy_roles_of_the_delayed_spec) {
    const std::string body =
        "INPUTS { e; } OUTPUTS { v; }\n"
        "INITIALLY { e; } PRESET { v; } REQUIRE { e -> X e; }\n"
        "ASSUME { G F e; } ASSERT { v -> e; } GUARANTEE { G F v; }";
    const std::string delayed =
        "INPUTS { e; } OUTPUTS { v; }\n"
        "INITIALLY { X e; } PRESET { v; } REQUIRE { X e -> X X e; }\n"
        "ASSUME { G F X e; } ASSERT { v -> X e; } GUARANTEE { G F v; }";
    expect(roles_string(tlsf_roles_of(parse_main(body, "Moore"))) ==
               roles_string(tlsf_roles_of(parse_main(delayed, "Mealy"))),
           "symbolic: Moore standard takes the delayed Mealy roles");
    expect(roles_string(tlsf_roles_of(parse_main(body, "Moore,Strict"))) ==
               roles_string(tlsf_roles_of(parse_main(delayed, "Mealy,Strict"))),
           "symbolic: Moore strict takes the delayed Mealy roles");
}

TEST(test_tlsf_without_consequent_drops_assumptions) {
    const std::vector<Conjunct> roles = tlsf_roles_of(
        parse_main("INPUTS { e; } OUTPUTS { v; }\n"
                   "PRESET { v; } ASSUME { G F e; } REQUIRE { e; }"));
    expect(roles_string(roles).find("A:") == std::string::npos,
           "symbolic: no consequent, no assumptions: " + roles_string(roles));
    const std::vector<Conjunct> strict = tlsf_roles_of(
        parse_main("INPUTS { e; } OUTPUTS { v; }\n"
                   "ASSERT { v; } ASSUME { G F e; } REQUIRE { e; }",
                   "Mealy,Strict"));
    expect(roles_string(strict).find("A:") == std::string::npos &&
               roles_string(strict).find("O:") != std::string::npos,
           "symbolic: strict ASSERT alone is no consequent: " +
               roles_string(strict));
}

TEST(test_syntax_screen) {
    const std::vector<std::pair<Conjunct, bool>> cases = {
        {{'H', "e & !f"}, false},
        {{'H', "X e"}, true},
        {{'A', "F G e"}, true},
        {{'G', "G F G (e -> v)"}, true},
        {{'G', "G G F G v"}, true},
        {{'G', "F G true"}, false},
        {{'G', "G F v"}, false},
        {{'G', "F G X v"}, false},  // not Boolean: left to the tool
        {{'O', "F G v"}, false},    // O is not screened
        {{'G', "((("}, false},      // unreadable: left to the tool
    };
    for (const auto& [conjunct, screened] : cases) {
        expect(symbolic::screened_out(conjunct) == screened,
               std::string("symbolic: screen of ") + conjunct.m_role + " " +
                   conjunct.m_ltl);
    }
}

TEST(test_decline_key_is_renaming_invariant) {
    expect(symbolic::decline_key({'G', "F G a"}) ==
               symbolic::decline_key({'G', "F G b"}),
           "symbolic: renamed conjuncts share a decline key");
    expect(symbolic::decline_key({'G', "F G a"}) !=
               symbolic::decline_key({'A', "F G a"}),
           "symbolic: the role is part of the decline key");
}

TEST(test_query_text) {
    expect(
        symbolic::query_text({{'A', "G F e"}, {'G', "G(v <-> e)"}}, {"e", "f"},
                             {"v"}) == "e,f\nv\nA G F e\nG G(v <-> e)\n",
        "symbolic: query text is inputs, outputs, then one role per line");
}

// The roles rebuild the formula the engine asks ltlsynt about, for every
// corpus specification but the slowest four, under both strictnesses.
TEST(test_roles_rebuild_the_tlsf_lowering) {
    std::size_t n_checked = 0;
    for (const std::filesystem::path& path : corpus("spec.tlsf")) {
        if (lowering_check_too_slow(path)) {
            continue;
        }
        tlsf::Specification spec = read_tlsf(path);
        for (const tlsf::Semantics semantics : k_semantics) {
            spec.m_semantics = semantics;
            const std::vector<Conjunct> roles = tlsf_roles_of(spec);
            expect(ltl_equivalent(role_formula(roles), spec.to_ltl()),
                   "symbolic: roles of " + path.string() + " under semantics " +
                       std::to_string(static_cast<int>(semantics)) +
                       " rebuild its lowering");
            ++n_checked;
        }
    }
    expect(n_checked >= 2, "symbolic: the lowering check covered the corpus");
}

// The system cannot copy an input it has not seen yet, whichever engine
// decides the query.
TEST(test_backend_reads_moore_as_moore) {
    const BackendOn backend(false);
    RealizabilityChecker checker;
    const std::string copy =
        "INPUTS { r; } OUTPUTS { g; } GUARANTEE { G (g <-> r); }";
    const tlsf::Specification mealy = parse_main(copy, "Mealy");
    expect(checker.check_realizability_ltl(
               mealy.to_game_ltl(), mealy.m_inputs, mealy.m_outputs,
               tlsf::specification_sides(mealy)) == std::optional<bool>(true),
           "symbolic: copying an input is realizable under Mealy");
    const tlsf::Specification moore = parse_main(copy, "Moore");
    expect(checker.check_realizability_ltl(
               moore.to_game_ltl(), moore.m_inputs, moore.m_outputs,
               tlsf::specification_sides(moore)) == std::optional<bool>(false),
           "symbolic: copying an input is unrealizable under Moore");
}

TEST(test_backend_decides_and_remembers_declines) {
    const BackendOn backend(false);
    RealizabilityChecker checker;
    const std::size_t decided = SymbolicStats::n_decided;
    const tlsf::Specification arbiter = tlsf::parse(k_unrealizable_arbiter);
    expect(
        checker.check_realizability_ltl(
            arbiter.to_ltl(), arbiter.m_inputs, arbiter.m_outputs,
            tlsf::specification_sides(arbiter)) == std::optional<bool>(false),
        "symbolic: the arbiter is unrealizable");
    expect(SymbolicStats::n_decided == decided + 1,
           "symbolic: the backend decided the arbiter");

    const std::size_t screened = SymbolicStats::n_screened;
    const std::size_t cached = SymbolicStats::n_cached_declines;
    const tlsf::Specification first =
        parse_main("INPUTS { e; } OUTPUTS { v; } GUARANTEE { F G (v <-> e); }");
    expect(checker.check_realizability_ltl(
               first.to_ltl(), first.m_inputs, first.m_outputs,
               tlsf::specification_sides(first)) == std::optional<bool>(true),
           "symbolic: ltlsynt decides a screened query");
    expect(SymbolicStats::n_screened == screened + 1,
           "symbolic: the screen took F G (v <-> e)");
    const tlsf::Specification renamed = parse_main(
        "INPUTS { f; } OUTPUTS { w; } GUARANTEE { F G (w <-> f); G(w | !w); "
        "}");
    expect(checker.check_realizability_ltl(
               renamed.to_ltl(), renamed.m_inputs, renamed.m_outputs,
               tlsf::specification_sides(renamed)) == std::optional<bool>(true),
           "symbolic: ltlsynt decides the renamed query");
    expect(SymbolicStats::n_cached_declines == cached + 1,
           "symbolic: the renamed conjunct hit the decline cache");
}

// The environment cannot keep G i and X !i both, so a broken guarantee still
// wins. symgame once skipped the game in which the system waits for an
// assumption to break whenever every assumption was a safety condition over
// inputs alone, and answered unrealizable. The fuzzer reached this shape
// through the simplifier, which fixed the outputs an assumption read.
TEST(test_backend_waits_for_an_assumption_the_environment_must_break) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { i; } OUTPUTS { o; } ASSUME { G i; X !i; } "
        "GUARANTEE { G o; G !o; }");
    RealizabilityChecker ltlsynt_checker;
    expect(ltlsynt_checker.check_realizability_ltl(
               spec.to_ltl(), spec.m_inputs, spec.m_outputs,
               tlsf::specification_sides(spec)) == std::optional<bool>(true),
           "symbolic: ltlsynt finds the specification realizable");
    const BackendOn backend(false);
    RealizabilityChecker checker;
    const std::size_t decided = SymbolicStats::n_decided;
    expect(checker.check_realizability_ltl(
               spec.to_ltl(), spec.m_inputs, spec.m_outputs,
               tlsf::specification_sides(spec)) == std::optional<bool>(true),
           "symbolic: the backend finds the specification realizable");
    expect(SymbolicStats::n_decided == decided + 1,
           "symbolic: the backend decided the specification");
}

// Shadow mode over the corpus but ventilator-controller: every query the
// backend decides is decided again by the rest of the checker, and a
// disagreement aborts.
TEST(test_shadow_agrees_over_the_corpus) {
    const BackendOn backend(true);
    const LtlsyntBudget budget(std::chrono::milliseconds(60'000));
    const std::size_t agreements = SymbolicStats::n_shadow_agreements;
    for (const std::filesystem::path& path : corpus("spec.tlsf")) {
        RealizabilityChecker checker;
        const tlsf::Specification spec = read_tlsf(path);
        (void)checker.check_realizability_ltl(spec.to_game_ltl(), spec.m_inputs,
                                              spec.m_outputs,
                                              tlsf::specification_sides(spec));
    }
    for (const std::filesystem::path& path : corpus("spec.json")) {
        if (shadow_check_too_slow(path)) {
            continue;
        }
        RealizabilityChecker checker;
        (void)checker.check_realizability(load_specification(path.string()));
    }
    for (const std::filesystem::path& path : corpus("spec.psp")) {
        RealizabilityChecker checker;
        const psp::Specification spec = psp::load_specification(path.string());
        (void)checker.check_realizability_ltl(spec.to_ltl(), spec.m_in_atoms,
                                              spec.m_out_atoms,
                                              psp::specification_sides(spec));
    }
    expect(SymbolicStats::n_shadow_agreements > agreements,
           "symbolic: shadow mode compared verdicts");
}

namespace {

// The escalate backend on for one test, with a short attempt of @p after and
// its counters cleared, and ltlsynt alone again afterwards.
class EscalationOn {
   public:
    explicit EscalationOn(std::chrono::milliseconds after) {
        reset();
        RealizabilityChecker::set_symbolic_escalation(
            true, after, std::chrono::milliseconds(10'000));
    }
    ~EscalationOn() {
        RealizabilityChecker::set_symbolic_escalation(
            false, std::chrono::milliseconds(250),
            std::chrono::milliseconds(2'000));
        reset();
    }
    EscalationOn(const EscalationOn&) = delete;
    EscalationOn& operator=(const EscalationOn&) = delete;
    EscalationOn(EscalationOn&&) = delete;
    EscalationOn& operator=(EscalationOn&&) = delete;

   private:
    static void reset() {
        SymbolicStats::n_escalations = 0;
        SymbolicStats::n_escalations_decided = 0;
        SymbolicStats::escalation_stopped = false;
        SymbolicStats::n_escalations_at_stop = 0;
    }
};

// No ltlsynt run answers within a millisecond, so every query escalates.
constexpr std::chrono::milliseconds k_always_escalate{1};

}  // namespace

TEST(test_escalation_hands_a_slow_query_to_symgame) {
    const EscalationOn escalation(k_always_escalate);
    const LtlsyntBudget budget(std::chrono::milliseconds(60'000));
    RealizabilityChecker checker;
    const std::size_t timeouts = RealizabilityChecker::n_timeouts;
    const tlsf::Specification arbiter = tlsf::parse(k_unrealizable_arbiter);
    expect(
        checker.check_realizability_ltl(
            arbiter.to_ltl(), arbiter.m_inputs, arbiter.m_outputs,
            tlsf::specification_sides(arbiter)) == std::optional<bool>(false),
        "symbolic: the escalated arbiter is unrealizable");
    expect(SymbolicStats::n_escalations == 1 &&
               SymbolicStats::n_escalations_decided == 1,
           "symbolic: symgame decided the escalated arbiter");
    expect(RealizabilityChecker::n_timeouts == timeouts,
           "symbolic: the short attempt's cut is not an ltlsynt timeout");
}

TEST(test_escalation_resumes_ltlsynt_when_symgame_declines) {
    const EscalationOn escalation(k_always_escalate);
    const LtlsyntBudget budget(std::chrono::milliseconds(60'000));
    RealizabilityChecker checker;
    const tlsf::Specification spec =
        parse_main("INPUTS { e; } OUTPUTS { v; } GUARANTEE { F G (v <-> e); }");
    expect(checker.check_realizability_ltl(
               spec.to_ltl(), spec.m_inputs, spec.m_outputs,
               tlsf::specification_sides(spec)) == std::optional<bool>(true),
           "symbolic: ltlsynt decides the query symgame declines");
    expect(SymbolicStats::n_escalations == 1 &&
               SymbolicStats::n_escalations_decided == 0,
           "symbolic: the declined escalation is counted undecided");
}

TEST(test_escalation_stops_when_symgame_decides_too_few) {
    const EscalationOn escalation(k_always_escalate);
    const LtlsyntBudget budget(std::chrono::milliseconds(60'000));
    const tlsf::Specification spec =
        parse_main("INPUTS { e; } OUTPUTS { v; } GUARANTEE { F G (v <-> e); }");
    // A fresh checker each time, so the query misses every memo and reaches
    // the escalation again.
    for (int each = 0; each < 9; ++each) {
        RealizabilityChecker checker;
        expect(
            checker.check_realizability_ltl(
                spec.to_ltl(), spec.m_inputs, spec.m_outputs,
                tlsf::specification_sides(spec)) == std::optional<bool>(true),
            "symbolic: ltlsynt decides every declined query");
    }
    expect(SymbolicStats::escalation_stopped &&
               SymbolicStats::n_escalations_at_stop == 8 &&
               SymbolicStats::n_escalations == 8,
           "symbolic: escalation stops after eight undecided escalations");
}
