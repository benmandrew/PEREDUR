#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "config.hpp"
#include "fitness/function.hpp"
#include "fitness/status.hpp"
#include "runner/black.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/fitness.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_fitness";

TEST(test_syntactic_self_similarity_is_one) {
    const Config cfg;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(r -> F g); }");
    expect(tlsf_syntactic_similarity(spec, spec, cfg) == 1.0,
           "syntactic: a spec is syntactically identical to itself");
}

TEST(test_semantic_self_similarity_is_one) {
    Config cfg;
    cfg.model_counting.default_bound = 4;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(r -> F g); }");
    bool found = false;
    for (const WeightedFitnessFunctionT<tlsf::Specification>& objective :
         tlsf_get_fitness_function(spec, cfg)) {
        if (objective.name != "semantic") {
            continue;
        }
        found = true;
        expect(objective(spec) == 1.0,
               "semantic: identical section formulae contribute nothing, so "
               "self similarity is 1.0");
    }
    expect(found, "semantic: default weights include the semantic objective");
}

// Repair S_c of the paper's running example keeps all three guarantees and
// adds one assumption. Under Eq. 8 the added assumption is a slot scoring 0
// beside three unchanged slots scoring 1, so both similarities give 3/4.
TEST(test_similarity_counts_an_added_assumption_as_a_slot) {
    Config cfg;
    cfg.model_counting.default_bound = 4;
    const std::string guarantees =
        "GUARANTEE { G !(g1 && g2); G (r1 -> g1); G (r2 -> g2); }";
    const tlsf::Specification original =
        parse_main("INPUTS { r1; r2; } OUTPUTS { g1; g2; } " + guarantees);
    const tlsf::Specification repair = parse_main(
        "INPUTS { r1; r2; } OUTPUTS { g1; g2; } "
        "ASSUME { G !(r1 && r2); } " +
        guarantees);
    expect(std::fabs(tlsf_syntactic_similarity(repair, original, cfg) - 0.75) <
               1e-12,
           "syntactic: an added assumption scores 0 beside three unchanged "
           "guarantees");
    bool found = false;
    for (const WeightedFitnessFunctionT<tlsf::Specification>& objective :
         tlsf_get_fitness_function(original, cfg)) {
        if (objective.name != "semantic") {
            continue;
        }
        found = true;
        expect(std::fabs(objective(repair) - 0.75) < 1e-12,
               "semantic: an added assumption scores 0 beside three unchanged "
               "guarantees, which score 1");
    }
    expect(found, "semantic: default weights include the semantic objective");
}

// The semantic objective of @p original, scored on @p spec.
double semantic_score(const tlsf::Specification& spec,
                      const tlsf::Specification& original, const Config& cfg) {
    for (const WeightedFitnessFunctionT<tlsf::Specification>& objective :
         tlsf_get_fitness_function(original, cfg)) {
        if (objective.name == "semantic") {
            return objective(spec);
        }
    }
    fail("semantic: default weights include the semantic objective");
    return 0.0;
}

// An ASSERT slot counts the traces of `G psi`, as the lowering states it, so
// it scores as the boxed pair does in GUARANTEE. `a & X !a` shares traces with
// `a`, and `G (a & X !a)` has none, so the two scores differ.
TEST(test_semantic_similarity_boxes_the_invariants) {
    Config cfg;
    cfg.model_counting.default_bound = 4;
    const std::string atoms = "INPUTS { r; } OUTPUTS { a; } ";
    const auto score = [&](const std::string& section,
                           const std::string& original,
                           const std::string& repair) {
        return semantic_score(
            parse_main(atoms + section + " { " + repair + "; }"),
            parse_main(atoms + section + " { " + original + "; }"), cfg);
    };
    const double asserted = score("ASSERT", "a", "a & X !a");
    const double required = score("REQUIRE", "a", "a & X !a");
    const double boxed = score("GUARANTEE", "G a", "G (a & X !a)");
    const double unboxed = score("GUARANTEE", "a", "a & X !a");
    expect(asserted == boxed && required == boxed,
           "semantic: a REQUIRE or ASSERT slot scores its formula under G");
    expect(boxed != unboxed,
           "semantic: the boxed and unboxed pairs score differently");
    const tlsf::Specification original =
        parse_main(atoms + "ASSERT { a; } GUARANTEE { a; }");
    const tlsf::Specification repair =
        parse_main(atoms + "ASSERT { a; } GUARANTEE { a & X !a; }");
    expect(tlsf_syntactic_similarity(repair, original, cfg) !=
               tlsf_syntactic_similarity(
                   parse_main(atoms + "ASSERT { a & X !a; } GUARANTEE { a; }"),
                   original, cfg),
           "syntactic: an ASSERT slot does not compare entries as written");
}

// The syntactic objective reads a REQUIRE or ASSERT slot as the lowering
// states it, `G psi`, as the semantic objective does. The extra `G` node
// differs between `G a` and `G (a & X !a)`, so the boxed pair scores lower than
// the unboxed one.
TEST(test_syntactic_similarity_boxes_the_invariants) {
    const Config cfg;
    const std::string atoms = "INPUTS { r; } OUTPUTS { a; } ";
    const auto score = [&](const std::string& section,
                           const std::string& original,
                           const std::string& repair) {
        return tlsf_syntactic_similarity(
            parse_main(atoms + section + " { " + repair + "; }"),
            parse_main(atoms + section + " { " + original + "; }"), cfg);
    };
    const double asserted = score("ASSERT", "a", "a & X !a");
    const double required = score("REQUIRE", "a", "a & X !a");
    const double boxed = score("GUARANTEE", "G a", "G (a & X !a)");
    const double unboxed = score("GUARANTEE", "a", "a & X !a");
    expect(asserted == boxed && required == boxed,
           "syntactic: a REQUIRE or ASSERT slot scores its formula under G");
    expect(boxed < unboxed,
           "syntactic: the boxed pair scores below the unboxed one");
    expect(score("ASSERT", "a & X !a", "a & X !a") == 1.0,
           "syntactic: an unchanged ASSERT slot still scores 1");
}

TEST(test_status_realizable_is_one) {
    const Config cfg;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(g <-> r); }");
    expect(tlsf_status(spec, cfg) == 1.0,
           "status: a realizable spec scores 1.0");
}

TEST(test_status_individually_unsatisfiable_formula_is_zero) {
    // One section formula that cannot hold on its own: the component tier.
    const Config cfg;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { g & !g; }");
    expect(tlsf_status(spec, cfg) == k_status_component_unsatisfiable,
           "status: an individually unsatisfiable section formula scores the "
           "component tier");
}

// REQUIRE and ASSERT hold at every step, so their components carry the `G` of
// the lowering: `a & X !a` is satisfiable, and `G (a & X !a)` is not.
TEST(test_status_components_box_the_invariants) {
    SatisfiabilityChecker checker;
    const tlsf::Specification spec = parse_main(
        "INPUTS { r; } OUTPUTS { g; } REQUIRE { r & X !r; } "
        "ASSERT { g & X !g; } GUARANTEE { g & X !g; }");
    const std::vector<std::string> components = tlsf_status_components(spec);
    expect(components.size() == 3, "status: one component per live entry");
    expect(checker.check_satisfiability(components[0]) ==
                   std::optional<bool>(false) &&
               checker.check_satisfiability(components[1]) ==
                   std::optional<bool>(false),
           "status: a REQUIRE or ASSERT component holds at every step");
    expect(checker.check_satisfiability(components[2]) ==
               std::optional<bool>(true),
           "status: a GUARANTEE component is taken as written");
}

// `X r` in ASSERT holds while REQUIRE's `r` does under strict semantics, which
// the environment can break by dropping `r` one step after it, and only on
// traces where `G r` holds under standard semantics, which it cannot. The walk
// must therefore refuse the ASSERT part of the strict specification alone.
TEST(test_status_mrs_walks_under_strict_semantics) {
    Config cfg;
    cfg.fitness.status_grading = StatusGrading::Mrs;
    const std::string body =
        "INPUTS { r; } OUTPUTS { g; } REQUIRE { r; } ASSERT { X r; } "
        "GUARANTEE { G (g <-> r); }";
    const auto with_semantics = [&body](const std::string& semantics) {
        return tlsf::parse("INFO { SEMANTICS: " + semantics + "; }\nMAIN {\n" +
                           body + "\n}\n");
    };
    expect(tlsf_status(with_semantics("Mealy"), cfg) == k_status_realizable,
           "status: the standard specification is realizable");
    expect(tlsf_status(with_semantics("Mealy,Strict"), cfg) == 0.5,
           "status: the strict walk keeps the guarantee and refuses the "
           "assertion");
}

TEST(test_status_mrs_jointly_unsatisfiable_guarantees_are_zero) {
    // `g` and `!g` are each satisfiable alone, so no component tier fires. The
    // MRS walk screens the whole specification for satisfiability first, so
    // the pair never reaches the walk.
    Config cfg;
    cfg.fitness.status_grading = StatusGrading::Mrs;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { g; !g; }");
    expect(tlsf_status(spec, cfg) == k_status_component_unsatisfiable,
           "status: jointly contradictory guarantees score 0 under MRS");
}

// The ladder is a shared scale, so this pins that the TLSF front end reaches
// every level of it rather than re-testing status_score_aurus. The sides are
// assumption_ltl() against guarantee_ltl(), which are AuRUS's own environment
// and system formulae, so a side is unsatisfiable exactly where its own
// conjuncts contradict.
TEST(test_status_aurus_grades_by_which_side_survives) {
    Config cfg;
    cfg.fitness.status_grading = StatusGrading::Aurus;
    const std::string atoms = "INPUTS { r; } OUTPUTS { g; } ";
    expect(tlsf_status(
               parse_main(atoms + "ASSUME { r; !r; } GUARANTEE { g; !g; }"),
               cfg) == k_status_component_unsatisfiable,
           "aurus: neither side satisfiable scores the bottom level");
    expect(
        tlsf_status(
            parse_main(atoms + "ASSUME { r; !r; } GUARANTEE { G(g <-> r); }"),
            cfg) == k_status_aurus_guarantees_only,
        "aurus: only the guarantee side satisfiable scores 0.05");
    expect(tlsf_status(parse_main(atoms + "GUARANTEE { g; !g; }"), cfg) ==
               k_status_aurus_assumptions_only,
           "aurus: only the assumption side satisfiable scores 0.1");
    expect(
        tlsf_status(parse_main(atoms + "ASSUME { G r; } GUARANTEE { G !r; }"),
                    cfg) == k_status_aurus_contradictory,
        "aurus: two sides that hold alone but not together score 0.2");
    expect(tlsf_status(parse_main(atoms + "GUARANTEE { G(g <-> r); }"), cfg) ==
               k_status_realizable,
           "aurus: a realizable spec scores 1.0");
}

// The divergence, on the TLSF path: `ASSUME { G F g }` is over the system's own
// output, so the system defeats it by never asserting g. The MRS walk rejects
// the guarantee that relies on that; the AuRUS ladder does not ask the
// question, because AuRUS does not.
TEST(test_status_aurus_does_not_penalise_an_ill_separated_spec) {
    Config cfg;
    const tlsf::Specification spec = parse_main(
        "INPUTS { r; } OUTPUTS { g; } ASSUME { G F g; } "
        "GUARANTEE { G (r -> g); }");
    expect(tlsf_status(spec, cfg) < k_status_realizable,
           "aurus: the MRS walk keeps an ill-separated spec below 1.0");
    cfg.fitness.status_grading = StatusGrading::Aurus;
    expect(tlsf_status(spec, cfg) == k_status_realizable,
           "aurus: the AuRUS ladder scores an ill-separated but realizable "
           "spec 1.0");
}

TEST(test_aggregate_scores_in_unit_interval) {
    Config cfg;
    cfg.model_counting.default_bound = 4;
    const tlsf::Specification spec =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(g <-> r); }");
    const auto fitness = tlsf_get_fitness_function(spec, cfg);
    expect(!fitness.empty(),
           "aggregate: default weights yield a non-empty fitness function");
    const double score = fitness(spec);
    expect(score >= 0.0 && score <= 1.0,
           "aggregate: the weighted score stays within [0, 1]");
}

TEST(test_status_reports_the_refused_conjunct) {
    // Slot 0 is a tombstone and slot 1 splits into two parts, so parts and
    // slots disagree. Slot 1 alone is realizable (o held true), and slot 2
    // lets o hold only with i, which the environment can keep false.
    const Config cfg;
    tlsf::Specification spec = parse_main(
        "INPUTS { i; } OUTPUTS { o; } "
        "GUARANTEE { o; G(i -> o) & G F o; G(o -> i); }");
    spec.m_guarantee[0].m_removed = true;
    std::vector<std::size_t> refused;
    const double score =
        tlsf_status(spec, cfg, {}, ComponentCheck::Included, &refused);
    expect(std::abs(score - (2.0 / 3.0)) < 1e-9,
           "status: the walk should keep two of three parts");
    expect(refused == std::vector<std::size_t>{2},
           "status: the refused set should name guarantee slot 2");
}

}  // namespace
