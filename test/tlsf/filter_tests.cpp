#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "correctness_filter.hpp"
#include "filter/bloat.hpp"
#include "filter/implication.hpp"
#include "filter/well_separation.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_filter";

// Under Moore semantics the system moves before it sees the step's inputs, so
// it can neither copy an input nor force it to differ from an output.
TEST(test_moore_game) {
    const std::string copy =
        "INPUTS { r; } OUTPUTS { g; } GUARANTEE { G (g <-> r); }";
    expect(is_realizable(parse_main(copy, "Mealy")),
           "moore: copying an input is realizable under Mealy");
    expect(!is_realizable(parse_main(copy, "Moore")),
           "moore: copying an input is unrealizable under Moore");

    const std::string match =
        "INPUTS { r; } OUTPUTS { g; } ASSUME { G (r <-> g); }";
    expect(specification_is_not_well_separated(parse_main(match, "Mealy"),
                                               global_real_checker()),
           "moore: under Mealy the system forces r != g");
    expect(!specification_is_not_well_separated(parse_main(match, "Moore"),
                                                global_real_checker()),
           "moore: under Moore the environment matches g");

    const tlsf::Specification moore = parse_main(copy, "Moore");
    expect(moore.to_ltl() == parse_main(copy, "Mealy").to_ltl(),
           "moore: to_ltl is the declared formula, undelayed");
    expect(moore.to_game_ltl() != moore.to_ltl(),
           "moore: the game formula delays the inputs");
}

// A base guarantee-only spec and a strictly weaker variant that adds a fairness
// assumption. Adding an assumption is a logical weakening: base => weaker but
// not conversely.
tlsf::Specification base_spec() {
    return parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); }");
}

tlsf::Specification weaker_spec() {
    return parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; } "
        "GUARANTEE { G (a -> b); }");
}

// --- tlsf_spec_implies ---

// The subsumption table answers from the monotonicity of the TLSF lowering
// rather than from an exec, and a wrong answer there is silent. Every verdict
// it produces is checked against the one ltlsynt gives for the same query on a
// checker that shares neither table nor memo. Both semantics are covered: the
// strict lowering carries `psi_s W !psi_e`, which is the term that makes
// REQUIRE occur twice and is the reason this needed checking at all.
TEST(test_tlsf_subsumption_agrees_with_ltlsynt) {
    // Ordered so later queries stand in a subsuming relation to earlier ones:
    // conjuncts are added and removed on both sides across the sequence.
    const std::string signals = "INPUTS { a; } OUTPUTS { b; } ";
    const std::vector<std::string> bodies = {
        signals + "GUARANTEE { G (a -> b); }",
        signals + "GUARANTEE { G (a -> b); G (!b); }",
        signals + "ASSUME { G F a; } GUARANTEE { G (a -> b); }",
        signals + "ASSUME { G F a; } GUARANTEE { G (a -> b); G (!b); }",
        signals + "REQUIRE { a; } GUARANTEE { G (a -> b); }",
        signals + "REQUIRE { a; } GUARANTEE { G (a -> b); G (!b); }",
        signals + "REQUIRE { a; } ASSERT { b; } GUARANTEE { G (a -> b); }",
        signals + "ASSERT { b; } GUARANTEE { G (a -> b); }",
        signals + "GUARANTEE { G (a -> b); }",
        signals + "GUARANTEE { G (!b); }",
    };
    for (const std::string_view semantics : {"Mealy", "Mealy,Strict"}) {
        RealizabilityChecker subsuming;
        for (const std::string& body : bodies) {
            std::string source = "INFO { SEMANTICS: ";
            source += semantics;
            source += "; }\nMAIN {\n";
            source += body;
            source += "\n}\n";
            const tlsf::Specification spec = tlsf::parse(source);
            const std::string formula = spec.to_ltl();
            const std::optional<bool> with_table =
                subsuming.check_realizability_ltl(
                    formula, spec.m_inputs, spec.m_outputs,
                    tlsf::specification_sides(spec));
            RealizabilityChecker fresh;
            const std::optional<bool> from_tool = fresh.check_realizability_ltl(
                formula, spec.m_inputs, spec.m_outputs);
            std::string message =
                "tlsf-filter: the subsumption table disagreed with ltlsynt "
                "under ";
            message += semantics;
            message += " on ";
            message += body;
            expect(with_table == from_tool, message);
        }
    }
}

// The same formula in PRESET and in GUARANTEE lowers differently and sits on
// different sides, so the two must never intern to one conjunct.
TEST(test_tlsf_sides_tag_their_sections) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { a; } OUTPUTS { b; } PRESET { b; } GUARANTEE { b; }");
    const SpecificationSides sides = tlsf::specification_sides(spec);
    expect(sides.m_guarantees.size() == 2,
           "tlsf-filter: PRESET and GUARANTEE conjuncts should both be listed");
    expect(sides.m_guarantees[0] != sides.m_guarantees[1],
           "tlsf-filter: one formula in two sections must be two conjuncts");
    // A tombstoned conjunct lowers as an absent one, so it must not be listed.
    tlsf::Specification deleted = spec;
    deleted.m_guarantee[0].m_removed = true;
    expect(tlsf::specification_sides(deleted).m_guarantees.size() == 1,
           "tlsf-filter: a deleted conjunct must not reach the sides");
}

TEST(test_spec_implies_reflexive) {
    SatisfiabilityChecker& checker = global_sat_checker();
    const tlsf::Specification spec = base_spec();
    expect(tlsf_spec_implies(spec, spec, checker).value_or(false),
           "spec_implies: a specification implies itself");
}

TEST(test_spec_implies_weakening_direction) {
    SatisfiabilityChecker& checker = global_sat_checker();
    const tlsf::Specification base = base_spec();
    const tlsf::Specification weaker = weaker_spec();
    expect(tlsf_spec_implies(base, weaker, checker).value_or(false),
           "spec_implies: the original implies the assumption-added weakening");
    expect(!tlsf_spec_implies(weaker, base, checker).value_or(true),
           "spec_implies: the weakening does not imply the original");
}

// An undecided query counts towards the implication report's timeout figure,
// as it does on the FRETISH path. 1ms cannot spawn a subprocess, so the query
// reaches the deadline rather than being decided ahead of it.
TEST(test_spec_implies_counts_a_timeout) {
    SatisfiabilityChecker checker;
    checker.set_timeout(std::chrono::milliseconds(1));
    const std::size_t before =
        ImplicationFilterStats::n_timeouts.load(std::memory_order_relaxed);
    expect(!tlsf_spec_implies(weaker_spec(), base_spec(), checker).has_value(),
           "spec_implies: a timed-out query is undecided");
    expect(ImplicationFilterStats::n_timeouts.load(std::memory_order_relaxed) ==
               before + 1,
           "spec_implies: an undecided query counts as an implication "
           "timeout");
}

// Dropping shared system conjuncts must never change a verdict, and a wrong one
// is silent, so every ordered pair is checked against the whole-formula query
// on a checker that shares no memo. Both semantics are covered, strict for the
// `psi_s W !psi_e` term, and the bodies share some environment sections and
// differ in others so that both the shortened and the declined route run.
TEST(test_tlsf_residual_agrees_with_whole_query) {
    const std::string signals = "INPUTS { a; c; } OUTPUTS { b; d; } ";
    const std::vector<std::string> bodies = {
        "REQUIRE { a; } ASSERT { b; } GUARANTEE { G (a -> F b); G F d; }",
        "REQUIRE { a; } ASSERT { b; } GUARANTEE { G (a -> F b); }",
        "REQUIRE { a; } ASSERT { b; d -> b; } GUARANTEE { G F d; }",
        "REQUIRE { a; } ASSERT { d -> b; } GUARANTEE { G (a -> F b); G F d; }",
        "REQUIRE { a; } PRESET { !b; } ASSERT { b; } GUARANTEE { G F d; }",
        "REQUIRE { a; } ASSERT { b; } GUARANTEE { G (a -> F b); G (c -> d); }",
        "REQUIRE { a; c -> a; } ASSERT { b; } GUARANTEE { G (a -> F b); }",
        "ASSUME { G F c; } ASSERT { b; } GUARANTEE { G (a -> F b); }",
    };
    const std::size_t residual_before =
        ImplicationFilterStats::n_residual_queries.load();
    const std::size_t settled_before =
        ImplicationFilterStats::n_residual_settled.load();
    for (const std::string_view semantics : {"Mealy", "Mealy,Strict"}) {
        std::vector<tlsf::Specification> specs;
        for (const std::string& body : bodies) {
            std::string source = "INFO { SEMANTICS: ";
            source += semantics;
            source += "; }\nMAIN {\n";
            source += signals + body;
            source += "\n}\n";
            specs.push_back(tlsf::parse(source));
        }
        SatisfiabilityChecker checker;
        for (std::size_t i = 0; i < specs.size(); ++i) {
            for (std::size_t j = 0; j < specs.size(); ++j) {
                if (i == j) {
                    continue;
                }
                SatisfiabilityChecker fresh;
                const std::optional<bool> whole = fresh.check_satisfiability(
                    "(" + specs[i].to_ltl() + ") & !(" + specs[j].to_ltl() +
                        ")",
                    QueryPolarity::ExpectUnsat);
                const std::optional<bool> implied =
                    tlsf_spec_implies(specs[i], specs[j], checker);
                std::string message = "tlsf-filter: the residual query ";
                message += "disagreed with the whole one under ";
                message += semantics;
                message += " on " + bodies[i] + " => " + bodies[j];
                expect(whole.has_value() && implied.has_value() &&
                           *implied == !*whole,
                       message);
            }
        }
    }
    expect(ImplicationFilterStats::n_residual_queries.load() > residual_before,
           "tlsf-filter: some pair must have asked a shortened query");
    expect(ImplicationFilterStats::n_residual_settled.load() > settled_before,
           "tlsf-filter: some pair must have been settled with no query");
}

// A residual is offered only where the environment sections agree, and only
// where it drops something.
TEST(test_tlsf_residual_declines_a_different_environment) {
    const tlsf::Specification guarded = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; } "
        "GUARANTEE { G (a -> b); G F b; }");
    const tlsf::Specification unguarded = parse_main(
        "INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); G F b; }");
    expect(!tlsf_residual_destination(guarded, unguarded).has_value(),
           "tlsf-filter: a different ASSUME must decline the residual");
    const tlsf::Specification fewer =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); }");
    const std::optional<tlsf::Specification> residual =
        tlsf_residual_destination(unguarded, fewer);
    expect(residual.has_value() && tlsf::count_live(residual->m_guarantee) == 0,
           "tlsf-filter: a shared GUARANTEE conjunct must be dropped");
    const tlsf::Specification other =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { G !b; }");
    expect(!tlsf_residual_destination(unguarded, other).has_value(),
           "tlsf-filter: a residual that drops nothing must be declined");
}

// The raw conjunction of @p section's live conjuncts, `true` where none.
std::string raw_conjunction(const tlsf::Section& section) {
    std::string out;
    for (const Formula& formula : tlsf::live_formulae(section)) {
        out += (out.empty() ? "(" : " & (") + formula.to_string() + ")";
    }
    return out.empty() ? "true" : out;
}

// Whether the six section queries of the pair order all hold, each asked
// whole on @p checker: @p dest's environment sections implying @p from's and
// @p from's system sections implying @p dest's. Nullopt where one is
// undecided.
std::optional<bool> six_section_queries(const tlsf::Specification& from,
                                        const tlsf::Specification& dest,
                                        SatisfiabilityChecker& checker) {
    std::vector<std::pair<const tlsf::Section*, const tlsf::Section*>> sides;
    const auto from_env = tlsf::assumption_sections_of(from);
    const auto dest_env = tlsf::assumption_sections_of(dest);
    const auto from_sys = tlsf::guarantee_sections_of(from);
    const auto dest_sys = tlsf::guarantee_sections_of(dest);
    for (std::size_t idx = 0; idx < from_env.size(); ++idx) {
        sides.emplace_back(dest_env[idx], from_env[idx]);
        sides.emplace_back(from_sys[idx], dest_sys[idx]);
    }
    for (const auto& [stronger, weaker] : sides) {
        const std::optional<bool> cex = checker.check_satisfiability(
            "(" + raw_conjunction(*stronger) + ") & !(" +
                raw_conjunction(*weaker) + ")",
            QueryPolarity::ExpectUnsat);
        if (!cex.has_value()) {
            return std::nullopt;
        }
        if (*cex) {
            return false;
        }
    }
    return true;
}

// A conjunct dropped because the rule proves one conjunct of the other side
// implies it must never change a verdict, and a wrong one is silent. The
// family is built so that the rule fires in system and environment sections:
// `b & d` over `b`, `a -> X b` over `a -> F b`, `!b & !d` over `!b`, `a` over
// `a | c`, `G a` over `G F a`, `!a & !c` over `!c`. Every ordered pair is
// checked under both semantics, the implication order against the
// whole-formula query and the pair order against the six raw section
// queries, each on a checker that shares no memo.
TEST(test_tlsf_rule_cover_agrees_with_whole_queries) {
    const std::string signals = "INPUTS { a; c; } OUTPUTS { b; d; } ";
    const std::vector<std::string> bodies = {
        "REQUIRE { a; } ASSERT { b & d; } GUARANTEE { G (a -> X b); G F d; }",
        "REQUIRE { a; } ASSERT { b; } GUARANTEE { G (a -> F b); G F d; }",
        "REQUIRE { a; } PRESET { !b & !d; } ASSERT { b; } GUARANTEE { G F d; }",
        "REQUIRE { a; } PRESET { !b; } ASSERT { d -> b; } GUARANTEE { G F d; }",
        "REQUIRE { a | c; } ASSERT { b; } GUARANTEE { G (a -> F b); }",
        "INITIALLY { !c; } ASSUME { G a; } GUARANTEE { G (a -> X b); }",
        "INITIALLY { !a & !c; } ASSUME { G F a; } GUARANTEE { G (a -> F b); }",
        "INITIALLY { !c; } ASSUME { G F a; } GUARANTEE { G F (a | d); }",
    };
    const std::size_t covered_before =
        ImplicationFilterStats::n_rule_covered.load();
    std::size_t ordered = 0;
    std::size_t pair_ordered = 0;
    for (const std::string_view semantics : {"Mealy", "Mealy,Strict"}) {
        std::vector<tlsf::Specification> specs;
        specs.reserve(bodies.size());
        for (const std::string& body : bodies) {
            specs.push_back(parse_main(signals + body, std::string(semantics)));
        }
        SatisfiabilityChecker checker;
        for (std::size_t i = 0; i < specs.size(); ++i) {
            for (std::size_t j = 0; j < specs.size(); ++j) {
                if (i == j) {
                    continue;
                }
                SatisfiabilityChecker fresh;
                const std::optional<bool> whole = fresh.check_satisfiability(
                    "(" + specs[i].to_ltl() + ") & !(" + specs[j].to_ltl() +
                        ")",
                    QueryPolarity::ExpectUnsat);
                const std::optional<bool> sections =
                    six_section_queries(specs[i], specs[j], fresh);
                const std::optional<bool> implied = tlsf_spec_implies(
                    specs[i], specs[j], checker, ImplicationOrder::Implication);
                const std::optional<bool> pair = tlsf_spec_implies(
                    specs[i], specs[j], checker, ImplicationOrder::Pair);
                std::string label = " under ";
                label += semantics;
                label += " on " + bodies[i] + " => " + bodies[j];
                expect(whole.has_value() && implied.has_value() &&
                           *implied == !*whole,
                       "tlsf-filter: the rule-shortened implication query "
                       "disagreed with the whole one" +
                           label);
                expect(sections.has_value() && pair.has_value() &&
                           *pair == *sections,
                       "tlsf-filter: the rule-shortened pair query disagreed "
                       "with the six section queries" +
                           label);
                ordered += static_cast<std::size_t>(implied.value_or(false));
                pair_ordered += static_cast<std::size_t>(pair.value_or(false));
            }
        }
    }
    expect(ImplicationFilterStats::n_rule_covered.load() > covered_before,
           "tlsf-filter: the rule must have covered some conjunct");
    expect(ordered > 0 && pair_ordered > 0,
           "tlsf-filter: some pair must be ordered under each order");
}

// --- assumption satisfiability ---

// The predicate behind both the per-generation vacuity filter and the
// final repair screen in tlsf::run_repair, so a vacuously-realizable elite
// cannot be written out as a repair.
TEST(test_unsatisfiable_assumptions_detected) {
    SatisfiabilityChecker& checker = global_sat_checker();

    // Contradictory assumptions: the antecedent of (A) -> (G) is false, so the
    // spec is realizable for free without repairing anything.
    const tlsf::Specification contradictory = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G a; G !a; } "
        "GUARANTEE { G (a -> b); }");
    expect(tlsf_has_unsatisfiable_assumptions(contradictory, checker),
           "vacuity: contradictory assumptions are detected as vacuous");

    expect(!tlsf_has_unsatisfiable_assumptions(weaker_spec(), checker),
           "vacuity: a satisfiable fairness assumption is not vacuous");

    // Conservative on the empty case: no assumptions is not vacuous, and the
    // check must not reach the solver at all.
    expect(!tlsf_has_unsatisfiable_assumptions(base_spec(), checker),
           "vacuity: a spec with no assumptions is kept");
}

TEST(test_vacuity_filter_drops_contradictory_assumptions) {
    const tlsf::Specification contradictory = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G a; G !a; } "
        "GUARANTEE { G (a -> b); }");
    const tlsf::Specification sound = weaker_spec();
    const FilterFunctionT<tlsf::Specification> filter =
        correctness_filter<tlsf::Specification>("vacuity", global_sat_checker(),
                                                global_real_checker());
    const std::vector<tlsf::Specification> survivors =
        filter({contradictory, sound, base_spec()});
    expect(survivors.size() == 2,
           "vacuity filter: the vacuous candidate is dropped, the satisfiable "
           "and the assumption-free ones kept");
    expect(std::none_of(survivors.begin(), survivors.end(),
                        [&contradictory](const tlsf::Specification& kept) {
                            return kept == contradictory;
                        }),
           "vacuity filter: the dropped candidate is the contradictory one");
}

// --- the syntactic half ---

// `true` and `false` are ordinary atoms in this AST, so the section formulae
// below parse as atoms and the screen reads them without a solver. Both specs
// have satisfiable assumption sides, so the solver would keep them: the screen
// is what rejects them, and it runs first.
TEST(test_trivial_section_literals_detected) {
    SatisfiabilityChecker& checker = global_sat_checker();

    const tlsf::Specification false_assumption = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; false; } "
        "GUARANTEE { G (a -> b); }");
    expect(tlsf_is_trivially_vacuous(false_assumption),
           "vacuity: a false ASSUME formula is trivially vacuous");
    expect(tlsf_is_vacuous(false_assumption, checker),
           "vacuity: the syntactic screen rejects what the solver would keep");

    const tlsf::Specification true_guarantee = parse_main(
        "INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); true; }");
    expect(tlsf_is_trivially_vacuous(true_guarantee),
           "vacuity: a true GUARANTEE formula is trivially vacuous");

    const tlsf::Specification true_assert =
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSERT { true; }");
    expect(tlsf_is_trivially_vacuous(true_assert),
           "vacuity: a true ASSERT formula is trivially vacuous");

    // The two sides are not symmetric: a `true` assumption is a no-op the
    // filter has no reason to reject, and a `false` guarantee makes the spec
    // unrealizable, which the search punishes on its own.
    const tlsf::Specification true_assumption = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { true; } "
        "GUARANTEE { G (a -> b); }");
    expect(!tlsf_is_trivially_vacuous(true_assumption),
           "vacuity: a true ASSUME formula is not trivially vacuous");

    const tlsf::Specification false_guarantee =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { false; }");
    expect(!tlsf_is_trivially_vacuous(false_guarantee),
           "vacuity: a false GUARANTEE formula is not trivially vacuous");

    expect(!tlsf_is_trivially_vacuous(weaker_spec()),
           "vacuity: an ordinary spec carries no trivial section literal");
}

TEST(test_vacuity_filter_drops_trivial_section_literals) {
    const tlsf::Specification true_guarantee = parse_main(
        "INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); true; }");
    const FilterFunctionT<tlsf::Specification> filter =
        correctness_filter<tlsf::Specification>("vacuity", global_sat_checker(),
                                                global_real_checker());
    const std::vector<tlsf::Specification> survivors =
        filter({true_guarantee, base_spec()});
    expect(survivors.size() == 1 && survivors[0] == base_spec(),
           "vacuity filter: the true-guarantee candidate is dropped");
}

// --- the semantic guarantee half ---

// `G (a | !a)` is valid but its root is a G, so the atom-only syntactic screen
// cannot see it. The parser does not simplify, so this also pins that the
// verdict does not depend on a simplification pass having run.
TEST(test_valid_guarantee_caught_only_semantically) {
    SatisfiabilityChecker& checker = global_sat_checker();
    const tlsf::Specification tautological =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a | !a); }");
    expect(!tlsf_is_trivially_vacuous(tautological),
           "vacuity: G (a | !a) is not a trivial section literal");
    expect(tlsf_has_valid_guarantee(tautological, checker),
           "vacuity: G (a | !a) is a valid guarantee");
    expect(tlsf_is_vacuous(tautological, checker),
           "vacuity: a valid guarantee makes the spec vacuous");

    expect(!tlsf_has_valid_guarantee(base_spec(), checker),
           "vacuity: G (a -> b) is falsifiable and demands something");
}

// Per formula, not over the guarantee conjunction: one gutted conjunct is
// enough, wherever it sits, so the early exit cannot change the verdict.
TEST(test_one_valid_guarantee_among_substantive_ones_rejects) {
    SatisfiabilityChecker& checker = global_sat_checker();
    expect(tlsf_has_valid_guarantee(
               parse_main("INPUTS { a; } OUTPUTS { b; } "
                          "GUARANTEE { G (a | !a); G (a -> b); }"),
               checker),
           "vacuity: a valid guarantee is caught when it comes first");
    expect(tlsf_has_valid_guarantee(
               parse_main("INPUTS { a; } OUTPUTS { b; } "
                          "GUARANTEE { G (a -> b); G (a | !a); }"),
               checker),
           "vacuity: a valid guarantee is caught when it comes last");
    // ASSERT is G-wrapped by the lowering, and `G psi` is valid exactly when
    // psi is, so the raw formula is the query.
    expect(tlsf_has_valid_guarantee(
               parse_main("INPUTS { a; } OUTPUTS { b; } "
                          "ASSERT { a | !a; } GUARANTEE { G (a -> b); }"),
               checker),
           "vacuity: a valid ASSERT formula is caught unwrapped");
}

// A non-answer keeps the candidate, matching the assumption side. 1ms cannot
// spawn a subprocess, and `!(G (a -> b))` does not fold to a constant, so the
// query reaches the deadline rather than being decided ahead of it.
TEST(test_guarantee_timeout_keeps_the_candidate) {
    SatisfiabilityChecker checker;
    checker.set_timeout(std::chrono::milliseconds(1));
    const std::size_t before = SatisfiabilityChecker::n_timeouts;
    expect(!tlsf_has_valid_guarantee(base_spec(), checker),
           "vacuity: a timed-out guarantee query keeps the candidate");
    expect(SatisfiabilityChecker::n_timeouts == before + 1,
           "vacuity: the guarantee query did time out, so the keep was the "
           "timeout policy and not an answer");
}

// The assumption side takes no such split: unsatisfiability does not
// distribute over conjunction, so each assumption is satisfiable alone while
// their conjunction is not.
TEST(test_assumption_side_stays_a_joint_query) {
    SatisfiabilityChecker& checker = global_sat_checker();
    expect(checker.check_satisfiability("G a").value_or(false) &&
               checker.check_satisfiability("G !a").value_or(false),
           "vacuity: 'G a' and 'G !a' are each satisfiable alone");
    expect(tlsf_has_unsatisfiable_assumptions(
               parse_main("INPUTS { a; } OUTPUTS { b; } ASSUME { G a; G !a; } "
                          "GUARANTEE { G (a -> b); }"),
               checker),
           "vacuity: 'G a' and 'G !a' are jointly unsatisfiable");
}

// --- bloat cap filter ---

TEST(test_bloat_cap_filter_drops_oversized) {
    const tlsf::Specification original =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { G (a -> b); }");
    // A candidate with a much larger guarantee formula than the original's.
    const tlsf::Specification bloated = parse_main(
        "INPUTS { a; } OUTPUTS { b; } "
        "GUARANTEE { G (((a & b) | (a & b)) -> ((a | b) & (a | b))); }");
    const FilterFunctionT<tlsf::Specification> filter =
        make_bloat_cap_filter(original, 2.0);
    const std::vector<tlsf::Specification> survivors =
        filter({original, bloated});
    expect(survivors.size() == 1 && survivors.front() == original,
           "bloat: the oversized candidate is dropped, the original kept");
}

// --- implication (maximality) filter ---

TEST(test_implication_filter_keeps_maximal) {
    SatisfiabilityChecker& checker = global_sat_checker();
    const tlsf::Specification base = base_spec();
    const tlsf::Specification weaker = weaker_spec();
    // base strictly dominates weaker (base => weaker, not conversely), so only
    // base is maximal.
    const FilterFunctionT<tlsf::Specification> filter =
        make_implication_filter<tlsf::Specification>(
            checker, ImplicationOrder::Implication);
    const std::vector<tlsf::Specification> maximal = filter({base, weaker});
    expect(maximal.size() == 1 && maximal.front() == base,
           "implication: only the dominating (stronger) spec is kept");
}

// `ASSUME { G F g }` over the output g: the system controls g and can simply
// never assert it, forcing the assumption to fail. `(G F g) -> false` is
// realizable, so the spec is vacuously satisfiable and not well-separated.
tlsf::Specification output_liveness_assumption_spec() {
    return parse_main(
        "INPUTS { r; } OUTPUTS { g; } ASSUME { G F g; } "
        "GUARANTEE { G (r -> g); }");
}

// `ASSUME { G (g -> F r) }` mentions the output g, yet the system cannot force
// it to fail: falsifying needs `F(g & G !r)`, and r is an input the environment
// can hold false forever. A reactive-environment assumption that is still
// well-separated.
tlsf::Specification reactive_output_assumption_spec() {
    return parse_main(
        "INPUTS { r; } OUTPUTS { g; } ASSUME { G (g -> F r); } "
        "GUARANTEE { G (r -> g); }");
}

TEST(test_well_separation_drops_output_liveness_assumption) {
    RealizabilityChecker checker;
    const FilterFunctionT<tlsf::Specification> filter =
        correctness_filter<tlsf::Specification>("not-well-separated",
                                                global_sat_checker(), checker);
    const std::vector<tlsf::Specification> kept =
        filter({output_liveness_assumption_spec()});
    expect(kept.empty(),
           "well-separation: a spec whose assumption the system can force to "
           "fail (G F <output>) is dropped");
}

TEST(test_well_separation_keeps_reactive_output_assumption) {
    RealizabilityChecker checker;
    const FilterFunctionT<tlsf::Specification> filter =
        correctness_filter<tlsf::Specification>("not-well-separated",
                                                global_sat_checker(), checker);
    const tlsf::Specification spec = reactive_output_assumption_spec();
    const std::vector<tlsf::Specification> kept = filter({spec});
    expect(kept.size() == 1 && kept.front() == spec,
           "well-separation: an output-referencing assumption the system "
           "cannot force to fail (G(<output> -> F <input>)) is kept");
}

TEST(test_well_separation_keeps_input_only_assumption) {
    RealizabilityChecker checker;
    const FilterFunctionT<tlsf::Specification> filter =
        correctness_filter<tlsf::Specification>("not-well-separated",
                                                global_sat_checker(), checker);
    // Input-only assumption: well-separated by construction, kept without a
    // realizability query.
    const tlsf::Specification spec = weaker_spec();
    const std::vector<tlsf::Specification> kept = filter({spec});
    expect(kept.size() == 1 && kept.front() == spec,
           "well-separation: an input-only assumption is kept");
}

// --- pair order ---

// Moving a REQUIRE conjunct into ASSUME as `G p` keeps the assumption
// conjunction but turns the strict guard `b W !p` into `G b`, a strictly
// stronger specification. Whole-side conjunctions would order the pair; the
// section-by-section order must not.
TEST(test_tlsf_pair_order_keeps_require_apart_from_assume) {
    const tlsf::Specification required =
        parse_main("INPUTS { p; } OUTPUTS { b; } REQUIRE { p; } ASSERT { b; }",
                   "Mealy,Strict");
    const tlsf::Specification assumed =
        parse_main("INPUTS { p; } OUTPUTS { b; } ASSUME { G p; } ASSERT { b; }",
                   "Mealy,Strict");
    SatisfiabilityChecker checker;
    expect(!tlsf_spec_implies(required, assumed, checker,
                              ImplicationOrder::Implication)
                .value_or(true),
           "tlsf_spec_implies: b W !p is strictly weaker than G b, so the "
           "REQUIRE form does not imply the ASSUME form");
    expect(
        !tlsf_spec_implies(required, assumed, checker, ImplicationOrder::Pair)
             .value_or(true),
        "tlsf_spec_implies: the pair order must not order the moved "
        "conjunct");
    expect(
        !tlsf_spec_implies(assumed, required, checker, ImplicationOrder::Pair)
             .value_or(true),
        "tlsf_spec_implies: nor the converse, the sections differing");
}

// Section by section agrees with the six raw section queries, and sits inside
// the implication order.
TEST(test_tlsf_pair_order_is_inside_implication) {
    const std::vector<tlsf::Specification> specs{
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; } "
                   "GUARANTEE { G (a -> b); }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; } "
                   "GUARANTEE { G (a -> F b); }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } "
                   "GUARANTEE { G (a -> b); }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSUME { G a; } "
                   "GUARANTEE { G b; }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSUME { G a; } "
                   "GUARANTEE { G (a -> b); }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } REQUIRE { a; } "
                   "ASSERT { b; }"),
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSERT { a -> b; }"),
    };
    SatisfiabilityChecker checker;
    std::size_t ordered = 0;
    std::size_t implication_only = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        for (std::size_t j = 0; j < specs.size(); ++j) {
            if (i == j) {
                continue;
            }
            const std::optional<bool> pair = tlsf_spec_implies(
                specs[i], specs[j], checker, ImplicationOrder::Pair);
            const std::optional<bool> whole = tlsf_spec_implies(
                specs[i], specs[j], checker, ImplicationOrder::Implication);
            expect(pair.has_value() && whole.has_value(),
                   "tlsf_spec_implies: every query should be decided");
            expect(!pair.value_or(false) || whole.value_or(false),
                   "tlsf_spec_implies: a pair-ordered pair must be ordered by "
                   "implication");
            ordered += static_cast<std::size_t>(pair.value_or(false));
            implication_only += static_cast<std::size_t>(
                whole.value_or(false) && !pair.value_or(false));
        }
    }
    expect(ordered > 0, "tlsf_spec_implies: some pair must be pair-ordered");
    expect(implication_only > 0,
           "tlsf_spec_implies: some pair must be ordered by implication alone");
}

// `ASSUME p; GUARANTEE q` and `GUARANTEE p -> q` lower to equivalent
// formulae, but neither relates to the other section by section: the first
// has the stronger environment and the second the weaker guarantee.
TEST(test_tlsf_pair_order_keeps_equivalent_lowerings_apart) {
    const tlsf::Specification assumed = parse_main(
        "INPUTS { p; } OUTPUTS { q; } ASSUME { p; } GUARANTEE { q; }");
    const tlsf::Specification guarded =
        parse_main("INPUTS { p; } OUTPUTS { q; } GUARANTEE { p -> q; }");
    SatisfiabilityChecker checker;
    for (const auto& [lhs, rhs] :
         {std::pair{&assumed, &guarded}, std::pair{&guarded, &assumed}}) {
        expect(tlsf_spec_implies(*lhs, *rhs, checker,
                                 ImplicationOrder::Implication) ==
                   std::optional<bool>(true),
               "tlsf_spec_implies: the two lowerings are equivalent");
        expect(tlsf_spec_implies(*lhs, *rhs, checker, ImplicationOrder::Pair) ==
                   std::optional<bool>(false),
               "tlsf_spec_implies: specifications related only as whole "
               "formulae are not related in the pair order");
    }
}

// Strengthening an environment section of the destination and weakening a
// system section are each a step down the pair order, and together they are
// one. The converse fails on either step.
TEST(test_tlsf_pair_order_holds_section_by_section) {
    const std::string signals = "INPUTS { a; c; } OUTPUTS { b; d; } ";
    const tlsf::Specification stronger = parse_main(
        signals + "ASSUME { G F a; } GUARANTEE { G (a -> F b); G F d; }");
    const tlsf::Specification weaker = parse_main(
        signals + "ASSUME { G F a; G F c; } GUARANTEE { G (a -> F (b | d)); }");
    SatisfiabilityChecker checker;
    expect(
        tlsf_spec_implies(stronger, weaker, checker, ImplicationOrder::Pair) ==
            std::optional<bool>(true),
        "tlsf_spec_implies: a stronger environment and weaker guarantee in "
        "the destination are implied");
    expect(
        tlsf_spec_implies(weaker, stronger, checker, ImplicationOrder::Pair) ==
            std::optional<bool>(false),
        "tlsf_spec_implies: the converse of a strict step is not implied");
}

// Under strict semantics REQUIRE and ASSERT are compared as written, though
// the lowering puts them either side of a `W`. Specifications with different
// semantics are not comparable, even where the sections are the same.
TEST(test_tlsf_pair_order_under_strict_semantics) {
    const std::string signals = "INPUTS { a; c; } OUTPUTS { b; d; } ";
    const tlsf::Specification stronger = parse_main(
        signals + "REQUIRE { a; } ASSERT { b & d; }", "Mealy,Strict");
    const tlsf::Specification weaker =
        parse_main(signals + "REQUIRE { a; c; } ASSERT { b; }", "Mealy,Strict");
    SatisfiabilityChecker checker;
    expect(
        tlsf_spec_implies(stronger, weaker, checker, ImplicationOrder::Pair) ==
            std::optional<bool>(true),
        "tlsf_spec_implies: a stronger REQUIRE and weaker ASSERT in the "
        "destination are implied under strict semantics");
    expect(
        tlsf_spec_implies(weaker, stronger, checker, ImplicationOrder::Pair) ==
            std::optional<bool>(false),
        "tlsf_spec_implies: the converse is not implied under strict "
        "semantics");
    const tlsf::Specification standard =
        parse_main(signals + "REQUIRE { a; } ASSERT { b & d; }", "Mealy");
    expect(tlsf_spec_implies(standard, stronger, checker,
                             ImplicationOrder::Pair) ==
                   std::optional<bool>(false) &&
               tlsf_spec_implies(stronger, standard, checker,
                                 ImplicationOrder::Pair) ==
                   std::optional<bool>(false),
           "tlsf_spec_implies: different semantics are not comparable");
}

// --- assumption vacuity ---

TEST(test_tlsf_guarantee_emptied_by_an_assumption_is_flagged) {
    SatisfiabilityChecker checker;
    const tlsf::Specification emptied = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G !a; } "
        "GUARANTEE { G (a -> b); }");
    expect(!tlsf_is_vacuous(emptied, checker),
           "tlsf vacuity: the plain test should pass the emptied guarantee");
    expect(tlsf_has_guarantee_valid_under_assumptions(emptied, checker),
           "tlsf assumption vacuity: the emptied guarantee should be flagged");
    const tlsf::Specification kept = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { G F a; } "
        "GUARANTEE { G (a -> b); }");
    expect(!tlsf_has_guarantee_valid_under_assumptions(kept, checker),
           "tlsf assumption vacuity: a constraining guarantee is kept");
}

// Each system section is judged in the context the lowering gives it. A
// strict ASSERT conjunct `!a | b` under REQUIRE `!a` holds wherever REQUIRE
// does, so its guard makes it vacuous with no INITIALLY at all; PRESET sits
// under INITIALLY alone, so ASSUME cannot empty it.
TEST(test_tlsf_assumption_vacuity_reads_each_section_in_context) {
    SatisfiabilityChecker checker;
    const tlsf::Specification strict_assert = parse_main(
        "INPUTS { a; } OUTPUTS { b; } REQUIRE { !a; } ASSERT { !a | b; }",
        "Mealy,Strict");
    expect(tlsf_has_guarantee_valid_under_assumptions(strict_assert, checker),
           "tlsf assumption vacuity: the strict guard should empty the "
           "ASSERT conjunct");
    const tlsf::Specification preset = parse_main(
        "INPUTS { a; } OUTPUTS { b; } ASSUME { !a; } PRESET { a -> b; }");
    expect(!tlsf_has_guarantee_valid_under_assumptions(preset, checker),
           "tlsf assumption vacuity: ASSUME does not guard PRESET");
    const tlsf::Specification initially = parse_main(
        "INPUTS { a; } OUTPUTS { b; } INITIALLY { !a; } PRESET { a -> b; }");
    expect(tlsf_has_guarantee_valid_under_assumptions(initially, checker),
           "tlsf assumption vacuity: INITIALLY does guard PRESET");
}

// The parts of one group are judged together: vacuous only when each holds in
// its own context. A part with no context is asked as plain validity, so a
// group is judged whole even where a part standing alone would be skipped.
TEST(test_tlsf_vacuity_judges_a_group_whole) {
    SatisfiabilityChecker checker;
    tlsf::Specification split = parse_main(
        "INPUTS { a; } OUTPUTS { b; } INITIALLY { !a; } PRESET { a -> b; } "
        "ASSERT { a -> X b; }",
        "Mealy,Strict");
    expect(tlsf_has_guarantee_valid_under_assumptions(split, checker),
           "group: ungrouped, the emptied PRESET part is flagged");
    split.m_preset[0].m_group = 1;
    split.m_assert[0].m_group = 1;
    expect(!tlsf_has_guarantee_valid_under_assumptions(split, checker),
           "group: grouped, the ASSERT part keeps the constraint");

    tlsf::Specification both = parse_main(
        "INPUTS { a; } OUTPUTS { b; } PRESET { a | !a; } "
        "ASSERT { b | !b; }",
        "Mealy,Strict");
    both.m_preset[0].m_group = 1;
    both.m_assert[0].m_group = 1;
    expect(tlsf_has_valid_guarantee(both, checker),
           "group: every part valid makes the group valid");
    expect(tlsf_has_guarantee_valid_under_assumptions(both, checker),
           "group: with no context, the parts are asked as plain validity");
    both.m_assert[0].m_formula =
        parse_main("INPUTS { a; } OUTPUTS { b; } ASSERT { a -> b; }")
            .m_assert[0]
            .m_formula;
    expect(!tlsf_has_valid_guarantee(both, checker),
           "group: one falsifiable part keeps the group");

    tlsf::Specification literal = parse_main(
        "INPUTS { a; } OUTPUTS { b; } PRESET { true; } ASSERT { a -> b; }");
    expect(tlsf_is_trivially_vacuous(literal),
           "group: ungrouped, a true PRESET part is trivially vacuous");
    literal.m_preset[0].m_group = 1;
    literal.m_assert[0].m_group = 1;
    expect(!tlsf_is_trivially_vacuous(literal),
           "group: a true part beside a substantive one is not");
    literal.m_assert[0].m_removed = true;
    expect(tlsf_is_trivially_vacuous(literal),
           "group: a true part whose partner is removed is");
}

}  // namespace
