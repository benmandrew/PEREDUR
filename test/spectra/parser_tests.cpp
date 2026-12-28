#include <chrono>
#include <cstddef>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "prop_formula.hpp"
#include "runner/black.hpp"
#include "runner/ltlfilt.hpp"
#include "spectra/reader.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/document.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/specification.hpp"

namespace {

constexpr std::string_view k_test_suite = "spectra_parser";

spectra::Reading read(const std::string& text) {
    return spectra::read(text, "test");
}

// Whether @p section holds exactly @p expected, each compared by equivalence
// with ltlfilt, in order.
bool holds(const tlsf::Section& section,
           const std::vector<std::string>& expected) {
    if (section.size() != expected.size()) {
        return false;
    }
    for (std::size_t i = 0; i < section.size(); ++i) {
        if (!ltl_equivalent(section[i].m_formula.to_string(), expected[i])) {
            return false;
        }
    }
    return true;
}

std::string shown(const tlsf::Section& section) {
    std::string out;
    for (const tlsf::SectionEntry& entry : section) {
        out += "[" + entry.m_formula.to_string() + "] ";
    }
    return out;
}

TEST(test_oracle_is_live) {
    expect(ltl_equivalent("a", "a"), "oracle: a is equivalent to itself");
    expect(!ltl_equivalent("a", "X(a)"), "oracle: a is not X a");
}

TEST(test_sections_follow_side_and_kind) {
    const spectra::Reading reading = read(
        "module M\n"
        "env boolean req;\n"
        "sys boolean grant;\n"
        "asm !req;\n"
        "gar ini !grant;\n"
        "asm G req -> next(!req);\n"
        "asm GF !req;\n"
        "gar always req -> next(grant);\n"
        "gar alwEv grant;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(spec.m_semantics == tlsf::Semantics::MealyStrict,
           "sections: a Spectra file reads as Mealy,Strict");
    expect(spec.m_inputs == std::vector<std::string>{"e_req"} &&
               spec.m_outputs == std::vector<std::string>{"s_grant"},
           "sections: env variables are inputs and sys ones outputs");
    expect(holds(spec.m_initially, {"!e_req"}), "sections: ini asm");
    expect(holds(spec.m_preset, {"!s_grant"}), "sections: ini gar");
    expect(holds(spec.m_require, {"e_req -> X !e_req"}),
           "sections: G asm, its outer G dropped: " + shown(spec.m_require));
    expect(holds(spec.m_assume, {"G F !e_req"}), "sections: GF asm");
    expect(holds(spec.m_assert, {"e_req -> X s_grant"}),
           "sections: G gar, its outer G dropped");
    expect(holds(spec.m_guarantee, {"G F s_grant"}), "sections: GF gar");
}

TEST(test_names_are_snake_case_behind_a_kind_prefix) {
    const spectra::Reading reading = read(
        "env boolean carAhead;\n"
        "sys boolean[2] doorOpen;\n"
        "aux boolean seen3X;\n"
        "gar G doorOpen[0] | doorOpen[1] | seen3X | carAhead;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(spec.m_inputs == std::vector<std::string>{"e_car_ahead"},
           "names: an env variable");
    expect(spec.m_outputs == std::vector<std::string>{"s_door_open__i0",
                                                      "s_door_open__i1",
                                                      "a_seen3_x"},
           "names: array cells and an aux variable");
}

// Off a power of two, every code at or above the last value decodes as it,
// so every bit pattern is a value. An env variable gets no domain constraint;
// a system one keeps a locked one in ASSERT, which only narrows its codes.
TEST(test_unused_codes_decode_as_the_last_value) {
    const spectra::Reading reading = read(
        "type Mode = {IDLE, RUN, STOP};\n"
        "env Mode mode;\n"
        "sys Int(0..3) speed;\n"
        "sys Int(0..2) level;\n"
        "gar G mode = STOP -> speed = 0;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(
        spec.m_inputs == std::vector<std::string>{"e_mode__b0", "e_mode__b1"},
        "domain: three values take two bits");
    expect(spec.m_outputs ==
               std::vector<std::string>{"s_speed__b0", "s_speed__b1",
                                        "s_level__b0", "s_level__b1"},
           "domain: four values take two bits");
    expect(spec.m_initially.empty() && spec.m_require.empty() &&
               spec.m_preset.empty(),
           "domain: the env variable gets no domain constraint: " +
               shown(spec.m_require));
    expect(
        holds(spec.m_assert, {"!(s_level__b0 & s_level__b1)",
                              "e_mode__b1 -> (!s_speed__b0 & !s_speed__b1)"}),
        "domain: only the system variable off a power of two is "
        "restricted, and STOP is code 2 and the unused code 3: " +
            shown(spec.m_assert));
    expect(spec.m_assert[0].m_locked && reading.m_names[4][0] == "domain:level",
           "domain: the constraint is locked and named after its variable");
    expect(!spec.m_assert[1].m_locked,
           "domain: the file's own guarantee is not locked");
}

// Two variables compare by their decoded values, so two codes that decode as
// one value are equal, in one domain and across two.
TEST(test_variables_compare_by_decoded_value) {
    const spectra::Reading reading = read(
        "env Int(0..2) a;\n"
        "sys Int(0..2) b;\n"
        "sys Int(0..4) c;\n"
        "gar G a = b;\n"
        "gar G a < b;\n"
        "gar G a <= c;\n"
        "gar G c = 4 -> a > 1;\n"
        "gar G a != c;\n");
    const tlsf::Specification& spec = reading.m_spec;
    // Codes 2 and 3 of a and b are the value 2, codes 4 to 7 of c the value 4.
    // The system domain constraints on b and c come first.
    const std::string is_a0 = "(!e_a__b0 & !e_a__b1)";
    const std::string is_a1 = "(e_a__b0 & !e_a__b1)";
    const std::string is_a2 = "e_a__b1";
    const std::string is_b0 = "(!s_b__b0 & !s_b__b1)";
    const std::string is_b1 = "(s_b__b0 & !s_b__b1)";
    const std::string is_b2 = "s_b__b1";
    const std::string is_c0 = "(!s_c__b0 & !s_c__b1 & !s_c__b2)";
    const std::string is_c1 = "(s_c__b0 & !s_c__b1 & !s_c__b2)";
    const std::string is_c2 = "(!s_c__b0 & s_c__b1 & !s_c__b2)";
    const std::string is_c4 = "s_c__b2";
    expect(holds(spec.m_assert,
                 {"!(s_b__b0 & s_b__b1)", "!s_c__b2 | (!s_c__b0 & !s_c__b1)",
                  "(" + is_a0 + " & " + is_b0 + ") | (" + is_a1 + " & " +
                      is_b1 + ") | (" + is_a2 + " & " + is_b2 + ")",
                  "(" + is_a0 + " & !" + is_b0 + ") | (" + is_a1 + " & " +
                      is_b2 + ")",
                  is_a0 + " | (" + is_a1 + " & !" + is_c0 + ") | (" + is_a2 +
                      " & !" + is_c0 + " & !" + is_c1 + ")",
                  is_c4 + " -> " + is_a2,
                  "!((" + is_a0 + " & " + is_c0 + ") | (" + is_a1 + " & " +
                      is_c1 + ") | (" + is_a2 + " & " + is_c2 + "))"}),
           "decoded: equality and order over aliased codes: " +
               shown(spec.m_assert));
}

TEST(test_integer_arithmetic_and_comparison) {
    const spectra::Reading reading = read(
        "sys Int(1..4) x;\n"
        "gar G x = 4 | x + 1 = 3;\n"
        "gar G x >= 2 -> x < 4;\n"
        "gar G x mod 2 = 0 -> next(x) = x;\n");
    const tlsf::Specification& spec = reading.m_spec;
    // x is 1 plus its code: 1 is code 0 (00), 2 is 01, 3 is 10, 4 is 11.
    const std::string is1 = "(!s_x__b0 & !s_x__b1)";
    const std::string is2 = "(s_x__b0 & !s_x__b1)";
    const std::string is4 = "(s_x__b0 & s_x__b1)";
    expect(
        holds(spec.m_assert,
              {is4 + " | " + is2, "!" + is1 + " -> !" + is4,
               "(" + is2 + " | " + is4 +
                   ") -> ((X s_x__b0 <-> s_x__b0) & (X s_x__b1 <-> s_x__b1))"}),
        "arithmetic: comparisons, an offset and mod over a code: " +
            shown(spec.m_assert));
}

TEST(test_a_variable_index_picks_a_row) {
    const spectra::Reading reading = read(
        "env boolean[2][2] grid;\n"
        "env Int(0..1) i;\n"
        "sys boolean ok;\n"
        "gar G grid[i][0] -> ok;\n"
        "gar G grid[1][i] -> ok;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(holds(spec.m_assert,
                 {"((!e_i__b0 & e_grid__i0__i0) | (e_i__b0 & e_grid__i1__i0)) "
                  "-> s_ok",
                  "((!e_i__b0 & e_grid__i1__i0) | (e_i__b0 & e_grid__i1__i1)) "
                  "-> s_ok"}),
           "arrays: a variable index in either dimension: " +
               shown(spec.m_assert));
}

TEST(test_defines_predicates_and_quantifiers) {
    const spectra::Reading reading = read(
        "define n := 3;\n"
        "type Cell = Int(0..(n-1));\n"
        "env boolean[n] req;\n"
        "sys boolean[n] ack;\n"
        "predicate answered(Cell c): req[c] -> next(ack[c]);\n"
        "gar G forall c in Cell. answered(c);\n"
        "gar G exists c in Cell. ack[c];\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(holds(spec.m_assert,
                 {"(e_req__i0 -> X s_ack__i0) & (e_req__i1 -> X s_ack__i1) & "
                  "(e_req__i2 -> X s_ack__i2)",
                  "s_ack__i0 | s_ack__i1 | s_ack__i2"}),
           "quantifiers: forall and exists over a range sized by a define: " +
               shown(spec.m_assert));
}

TEST(test_prev_in_a_guarantee_is_shifted) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "sys boolean b;\n"
        "gar G PREV(a) -> b;\n");
    const tlsf::Specification& spec = reading.m_spec;
    // At time 0 PREV is false, so the step-0 instance is true and goes.
    expect(spec.m_preset.empty(), "prev: the step-0 instance is valid");
    expect(holds(spec.m_assert, {"e_a -> X s_b"}),
           "prev: the constraint is read one step on: " + shown(spec.m_assert));
}

// The step-0 instance of `G ((c | PREV(a)) -> next(b))` is `c -> X b`, which
// the initial assumption `!c` makes redundant. The two parts share a group, so
// the vacuity checks judge the constraint whole and keep it; a constraint read
// as one part has no group.
TEST(test_prev_split_parts_share_a_group) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "env boolean c;\n"
        "sys boolean b;\n"
        "asm ini !c;\n"
        "gar G (c | PREV(a)) -> next(b);\n"
        "gar G a -> b;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(holds(spec.m_preset, {"e_c -> X s_b"}),
           "prev group: the step-0 instance is kept: " + shown(spec.m_preset));
    expect(spec.m_assert.size() == 2,
           "prev group: two ASSERT parts: " + shown(spec.m_assert));
    expect(spec.m_preset[0].m_group != 0 &&
               spec.m_preset[0].m_group == spec.m_assert[0].m_group,
           "prev group: the parts of the split constraint share a group");
    expect(spec.m_assert[1].m_group == 0,
           "prev group: an unsplit constraint stands alone");
    expect(spec.m_initially[0].m_group == 0,
           "prev group: an initial constraint stands alone");
    SatisfiabilityChecker checker;
    expect(!tlsf_has_guarantee_valid_under_assumptions(spec, checker),
           "prev group: a redundant step instance does not make the "
           "constraint vacuous");
    tlsf::Specification alone = spec;
    alone.m_preset[0].m_group = 0;
    expect(tlsf_has_guarantee_valid_under_assumptions(alone, checker),
           "prev group: judged alone, the step instance is vacuous");
}

// PCar 888 (SYNTECH15): the step-0 copy of the PREV guarantee at line 85 reads
// `parkResult = PARALLEL`, which the initial assumption `parkResult = NA`
// falsifies. Judged alone, it made every candidate that kept it vacuous.
TEST(test_pcar_prev_guarantee_is_not_vacuous) {
    const std::string path =
        std::string(PEREDUR_EXAMPLES_DIR) +
        "/spectra-syntech/SYNTECH15/unrealizable/"
        "PCarLTL_Unrealizable_V_2_unrealizable.0_888_PCar_fixed_unrealizable."
        "spectra";
    const std::ifstream input(path);
    if (!input) {
        fail("cannot read " + path);
    }
    std::stringstream text;
    text << input.rdbuf();
    const spectra::Reading reading = spectra::read(text.str(), "pcar");
    SatisfiabilityChecker checker;
    expect(!tlsf_has_guarantee_valid_under_assumptions(reading.m_spec, checker),
           "pcar: no guarantee is vacuous under the assumptions");
}

TEST(test_prev_shifts_an_assumption_reading_the_past_system) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "sys boolean b;\n"
        "asm G PREV(b) -> a;\n");
    expect(holds(reading.m_spec.m_require, {"s_b -> X e_a"}),
           "prev: an assumption whose shift reads the system only now is "
           "shifted: " +
               shown(reading.m_spec.m_require));
    expect(reading.m_spec.m_inputs == std::vector<std::string>{"e_a"},
           "prev: no input is added");
}

TEST(test_prev_over_a_later_system_move_in_an_assumption) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "sys boolean b;\n"
        "asm G PREV(a) -> !b;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(spec.m_inputs == std::vector<std::string>{"e_a", "p_prev0"},
           "prev: the assumption reads a fresh input for PREV(a)");
    expect(holds(spec.m_initially, {"!p_prev0"}),
           "prev: the input starts false: " + shown(spec.m_initially));
    expect(holds(spec.m_require, {"p_prev0 -> !s_b", "X p_prev0 <-> e_a"}),
           "prev: the assumption is unshifted, and the input defined: " +
               shown(spec.m_require));
    expect(!spec.m_require[0].m_locked && spec.m_require[1].m_locked &&
               spec.m_initially[0].m_locked,
           "prev: the definition is locked and the assumption is not");
}

TEST(test_prev_over_next_in_a_pattern_argument) {
    const spectra::Reading reading = read(
        "import \"patterns/DwyerPatterns.spectra\"\n"
        "env boolean q;\n"
        "sys boolean s;\n"
        "gar pRespondsToS(PREV(next(s) & !s), q);\n");
    const tlsf::Specification& spec = reading.m_spec;
    // PREV(next(s) & !s) is s now and PREV(!s), from the second step on.
    expect(
        spec.m_inputs == std::vector<std::string>{"e_q", "p_prev0", "p_prev1"},
        "prev over next: inputs for PREV(s) and PREV(true)");
    expect(
        holds(spec.m_guarantee, {"G((s_s & !p_prev0 & p_prev1) -> F e_q)"}),
        "prev over next: the argument reads s now: " + shown(spec.m_guarantee));
    expect(holds(spec.m_require, {"X p_prev0 <-> s_s", "X p_prev1"}),
           "prev over next: the inputs' definitions: " + shown(spec.m_require));
}

TEST(test_since_reads_a_locked_input) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "env boolean b;\n"
        "sys boolean c;\n"
        "gar G (a SINCE b) -> c;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(spec.m_inputs == std::vector<std::string>{"e_a", "e_b", "p_since0"},
           "since: a fresh input stands for PREV(a SINCE b)");
    expect(
        holds(spec.m_assert, {"(e_b | (e_a & p_since0)) -> s_c"}),
        "since: the operator reads the current state: " + shown(spec.m_assert));
    expect(
        holds(spec.m_initially, {"!p_since0"}) &&
            holds(spec.m_require, {"X p_since0 <-> (e_b | (e_a & p_since0))"}),
        "since: the input's definition: " + shown(spec.m_require));
    expect(spec.m_initially[0].m_locked && spec.m_require[0].m_locked,
           "since: the definition is locked");
}

TEST(test_a_monitor_is_a_locked_output) {
    const spectra::Reading reading = read(
        "env boolean a;\n"
        "sys boolean b;\n"
        "monitor boolean seen {\n"
        "  !seen;\n"
        "  G next(seen) <-> (seen | a);\n"
        "}\n"
        "gar G seen -> b;\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(spec.m_outputs == std::vector<std::string>{"s_b", "m_seen"},
           "monitor: the monitor is an output");
    expect(holds(spec.m_preset, {"!m_seen"}) && spec.m_preset[0].m_locked,
           "monitor: its initial constraint is a locked PRESET entry");
    expect(spec.m_assert.size() == 2 && spec.m_assert[0].m_locked &&
               !spec.m_assert[1].m_locked,
           "monitor: its safety constraint is a locked ASSERT entry");
    expect(reading.m_names[4][0] == "monitor:seen",
           "monitor: its entries are named after it");
}

TEST(test_library_and_local_patterns) {
    const spectra::Reading reading = read(
        "import \"patterns/DwyerPatterns.spectra\"\n"
        "env boolean p;\n"
        "env boolean q;\n"
        "sys boolean s;\n"
        "pattern respondsTo(t, r) {\n"
        "  var boolean done;\n"
        "  done;\n"
        "  G (next(done) iff (r or done and !t));\n"
        "  GF (done);\n"
        "}\n"
        "gar pRespondsToS(p, s);\n"
        "gar G pHolds_afterQuntilR(s, p, q);\n"
        "asm notP_beforeR(p, q);\n"
        "gar respondsTo(q, s);\n");
    const tlsf::Specification& spec = reading.m_spec;
    expect(holds(spec.m_guarantee,
                 {"G(e_p -> F s_s)", "G((e_p & !e_q) -> (s_s W e_q))",
                  "G(e_q -> F s_s)"}),
           "patterns: library calls and a local respondsTo, by their LTL: " +
               shown(spec.m_guarantee));
    expect(holds(spec.m_assume, {"(!e_p U e_q) | !F e_q"}),
           "patterns: an assumption pattern goes in ASSUME");
}

TEST(test_unsupported_constructs) {
    expect_throws<spectra::Unsupported>(
        [] { read("env boolean a;\ncounter c(0..3) { c = 0; }\n"); },
        "unsupported: counter", "counter");
    expect_throws<spectra::Unsupported>(
        [] { read("import \"Other.spectra\"\nenv boolean a;\n"); },
        "unsupported: another import", "import");
    expect_throws<spectra::Unsupported>(
        [] { read("env boolean a;\ngar pattern12(a, a);\n"); },
        "unsupported: a library pattern with no LTL", "library pattern");
    expect_throws<spectra::Unsupported>(
        [] {
            read(
                "env boolean a;\n"
                "pattern p(x) { var boolean y; y; G next(y) = x; GF y; }\n"
                "gar p(a);\n");
        },
        "unsupported: an unknown local pattern", "local pattern");
}

// A sum by cases renders to a tree exponential in its terms. Eight terms
// would be over 13 million nodes; the reader refuses them at once.
TEST(test_a_formula_too_large_to_write_out) {
    const auto start = std::chrono::steady_clock::now();
    expect_throws<spectra::Unsupported>(
        [] {
            read(
                "env Int(0..5) x;\n"
                "sys boolean ok;\n"
                "gar G x + x + x + x + x + x + x + x >= 0 | ok;\n");
        },
        "unsupported: a sum too large to write out", "written out");
    expect(std::chrono::steady_clock::now() - start < std::chrono::seconds(10),
           "unsupported: the large sum is refused within 10 s");
    expect(read("env Int(0..5) x;\n"
                "sys boolean ok;\n"
                "gar G x + x + x >= 2 | ok;\n")
                   .m_spec.m_assert.size() == 1,
           "unsupported: a short sum still reads");
}

TEST(test_errors) {
    expect_throws<std::invalid_argument>(
        [] { read("env boolean a;\ngar G b;\n"); }, "error: an unknown name",
        "unknown name b");
    expect_throws<std::invalid_argument>(
        [] { read("define d := !d;\nenv boolean a;\ngar d;\n"); },
        "error: a recursive define", "recursive");
    expect_throws<std::invalid_argument>(
        [] {
            read(
                "env boolean a;\n"
                "predicate p(boolean x): p(x);\n"
                "gar p(a);\n");
        },
        "error: a recursive predicate", "nested too deep");
    expect_throws<std::invalid_argument>(
        [] { read("env boolean a;\ngar G a + 1;\n"); },
        "error: arithmetic on a Boolean", "Boolean");
    expect_throws<std::invalid_argument>(
        [] { read("env boolean a;\ngar G a $ a;\n"); },
        "error: a character outside the language", "cannot read");
    expect_throws<std::invalid_argument>(
        [] { read("sys Int(0..99999999999999999999) x;\n"); },
        "error: a number out of range", "out of range");
    expect_throws<std::invalid_argument>(
        [] {
            read("sys boolean a;\ngar " + std::string(1000, '(') + "a" +
                 std::string(1000, ')') + ";\n");
        },
        "error: nesting too deep", "nested too deep");
}

TEST(test_drop_valid) {
    spectra::Reading reading = read(
        "env boolean a;\n"
        "sys boolean b;\n"
        "gar tautology: G (a & b) -> b;\n"
        "gar G a -> b;\n"
        "asm GF a -> (a | b);\n");
    const std::vector<std::string> dropped =
        spectra::drop_valid(reading, [](const Formula& formula) {
            return spot_satisfiable(formula.to_string(),
                                    std::chrono::seconds(60));
        });
    expect(dropped == std::vector<std::string>{"assume:#1", "assert:tautology"},
           "drop_valid: the two valid entries are dropped and named");
    expect(reading.m_spec.m_assume.empty() &&
               reading.m_spec.m_assert.size() == 1 &&
               reading.m_names[4].size() == 1,
           "drop_valid: the rest stay, names kept parallel");
}

TEST(test_state_abstraction) {
    const std::optional<Formula> abstracted =
        spectra::state_abstraction(Formula::make_unary(
            Formula::Kind::Globally,
            Formula::make_binary(
                Formula::Kind::Implies, Formula::make_atom("a"),
                Formula::make_unary(
                    Formula::Kind::Next,
                    Formula::make_unary(Formula::Kind::Next,
                                        Formula::make_atom("b"))))));
    expect(abstracted.has_value() &&
               abstracted->to_string() == Formula("a -> b__x2").to_string(),
           "state abstraction: X chains become fresh atoms");
    expect(!spectra::state_abstraction(
                Formula::make_unary(Formula::Kind::Eventually,
                                    Formula::make_atom("a")))
                .has_value(),
           "state abstraction: F has none");
}

TEST(test_parse_document_routes_by_extension) {
    const tlsf::Specification spec = tlsf::parse_document(
        "env boolean a;\nsys boolean b;\ngar G a -> b;\n", "x/Some.spectra");
    expect(spec.m_title == "Some" && spec.m_assert.size() == 1,
           "document: a .spectra path reads as Spectra, titled by its stem");
    expect(tlsf::is_document("a.spectra") && tlsf::is_document("a.tlsf") &&
               !tlsf::is_document("a.psp"),
           "document: .tlsf and .spectra are TLSF documents");
}

}  // namespace
