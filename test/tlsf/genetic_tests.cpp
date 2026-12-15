#include <cmath>
#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config.hpp"
#include "correctness_filter.hpp"
#include "filter/implication.hpp"
#include "genetic/generation.hpp"
#include "genetic/mutation.hpp"
#include "genetic/random_source.hpp"
#include "ltl_oracle.hpp"
#include "prop_formula.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/crossover.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/fitness.hpp"
#include "tlsf/mutation.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_genetic";

bool is_temporal(Formula::Kind kind) {
    switch (kind) {
        case Formula::Kind::Next:
        case Formula::Kind::Eventually:
        case Formula::Kind::Globally:
        case Formula::Kind::Until:
        case Formula::Kind::Release:
        case Formula::Kind::WeakUntil:
            return true;
        default:
            return false;
    }
}

// Multiset of temporal operator kinds encountered in a formula, used to assert
// the temporal skeleton is preserved under mutation.
void collect_temporal(const Formula& formula, std::multiset<int>& out) {
    if (is_temporal(formula.kind())) {
        out.insert(static_cast<int>(formula.kind()));
    }
    switch (formula.kind()) {
        case Formula::Kind::Atom:
            break;
        case Formula::Kind::Not:
        case Formula::Kind::Next:
        case Formula::Kind::Eventually:
        case Formula::Kind::Globally: {
            const auto child = formula.unary_child();
            if (child.has_value()) {
                collect_temporal(*child, out);
            }
            break;
        }
        default: {
            const auto children = formula.binary_children();
            if (children.has_value()) {
                collect_temporal(children->first, out);
                collect_temporal(children->second, out);
            }
            break;
        }
    }
}

std::multiset<int> temporal_kinds(const Formula& formula) {
    std::multiset<int> kinds;
    collect_temporal(formula, kinds);
    return kinds;
}

bool contains_kind(const Formula& formula, Formula::Kind kind) {
    if (formula.kind() == kind) {
        return true;
    }
    if (const auto child = formula.unary_child(); child.has_value()) {
        return contains_kind(*child, kind);
    }
    if (const auto children = formula.binary_children(); children.has_value()) {
        return contains_kind(children->first, kind) ||
               contains_kind(children->second, kind);
    }
    return false;
}

TEST(test_mutation_preserves_temporal_skeleton) {
    Config cfg;
    cfg.tlsf.mutation.p_temporal =
        0.0;  // isolate the skeleton-preserving rewrite
    cfg.mutation.p_monotone =
        0.0;  // ... which the monotone arm is offered ahead of
    const tlsf::Specification original = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } GUARANTEE { G(req -> F "
        "grant); }");
    const std::multiset<int> skeleton =
        temporal_kinds(original.m_guarantee.front().m_formula);
    expect(!original.m_guarantee.front().m_formula.is_propositional(),
           "mutation: the seed formula is genuinely temporal");

    for (std::size_t seed = 0; seed < 40; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(original, rng, cfg);
        expect(mutated.m_guarantee.size() == 1,
               "mutation: guarantee section shape is preserved");
        const Formula& formula = mutated.m_guarantee.front().m_formula;
        expect(!formula.is_propositional(),
               "mutation: the temporal structure survives mutation");
        expect(temporal_kinds(formula) == skeleton,
               "mutation: the multiset of temporal operators is unchanged");
        expect(!formula.to_string().empty(),
               "mutation: mutated formula has a well-formed string form");
    }
}

// tlsf.mutation.p_assumption is the probability of picking the assumption side;
// the guarantee side takes the complement. Both sides hold formulae here, so
// neither can be reached by the empty-side fallback and the probability alone
// decides.
TEST(test_mutation_side_probability_selects_side) {
    tlsf::Specification spec;
    spec.m_inputs = {"a"};
    spec.m_outputs = {"b"};
    spec.m_assume = {Formula("a")};
    spec.m_guarantee = {Formula("b")};

    // A rewrite can land back on the formula it started from, so "this side was
    // selected" is not observable directly. "This side was never selected" is:
    // an untouched side is bit-identical across every seed. Count the seeds on
    // which each side actually changed and read the zeroes as exclusions.
    constexpr std::size_t k_seeds = 200;
    auto changed_counts = [&spec](double p_assumption) {
        Config cfg;
        cfg.mutation.p_add_assumption = 0.0;  // isolate the rewrite path
        cfg.mutation.p_remove_guarantee = 0.0;
        cfg.tlsf.mutation.p_assumption = p_assumption;
        std::pair<std::size_t, std::size_t> counts{0, 0};
        for (std::size_t seed = 0; seed < k_seeds; ++seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
            if (mutated.m_assume != spec.m_assume) {
                ++counts.first;
            }
            if (mutated.m_guarantee != spec.m_guarantee) {
                ++counts.second;
            }
        }
        return counts;
    };

    expect(changed_counts(0.0).first == 0,
           "mutation: p_assumption = 0 never touches the assumption side");
    expect(changed_counts(1.0).second == 0,
           "mutation: p_assumption = 1 never touches the guarantee side");

    const auto [assume_changed, guarantee_changed] = changed_counts(0.5);
    expect(assume_changed > 0 && guarantee_changed > 0,
           "mutation: p_assumption = 0.5 reaches both sides");
    // The two sections are single atoms, so their no-op rates match and the
    // observed counts stay comparable at an even split.
    expect(assume_changed * 2 > guarantee_changed &&
               guarantee_changed * 2 > assume_changed,
           "mutation: p_assumption = 0.5 splits evenly");
}

// The monotone arm takes the direction that weakens the specification, as on
// FRETISH: a guarantee weakens and an assumption strengthens. A coin would
// strengthen half the guarantees, and a strengthening of an unrealizable
// candidate can never repair it.
TEST(test_monotone_arm_weakens_the_specification) {
    tlsf::Specification spec;
    spec.m_inputs = {"a"};
    spec.m_outputs = {"b", "c"};
    spec.m_assume = {Formula("G (a -> F b)")};
    spec.m_guarantee = {Formula("G (a -> (b & X c))")};
    constexpr std::size_t k_seeds = 40;
    for (const double p_assumption : {0.0, 1.0}) {
        const bool assumption = p_assumption == 1.0;
        Config cfg;
        cfg.mutation.p_add_assumption = 0.0;
        cfg.mutation.p_remove_guarantee = 0.0;
        cfg.mutation.p_monotone = 1.0;
        cfg.tlsf.mutation.p_assumption = p_assumption;
        std::vector<Implication> queries;
        for (std::size_t seed = 0; seed < k_seeds; ++seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
            const std::string parent =
                (assumption ? spec.m_assume : spec.m_guarantee)[0]
                    .m_formula.to_string();
            const std::string child =
                (assumption ? mutated.m_assume : mutated.m_guarantee)[0]
                    .m_formula.to_string();
            queries.push_back(assumption ? Implication{child, parent}
                                         : Implication{parent, child});
        }
        for (const bool held : ltl_implications(queries)) {
            expect(held, assumption ? "monotone arm: an assumption strengthens"
                                    : "monotone arm: a guarantee weakens");
        }
    }
}

TEST(test_temporal_mutation_changes_skeleton) {
    // With tlsf.mutation.p_temporal forced to 1, the chosen formula is
    // rewritten by the Brizzio-style operator, which is allowed to
    // insert/drop/swap temporal operators. Over a range of seeds the temporal
    // skeleton must actually change at least once, and every result must stay
    // well-formed.
    Config cfg;
    cfg.tlsf.mutation.p_temporal = 1.0;
    cfg.mutation.p_monotone = 0.0;  // the monotone arm is offered ahead of it
    cfg.mutation.p_add_assumption = 0.0;  // isolate the rewrite path
    cfg.mutation.p_remove_guarantee = 0.0;
    const tlsf::Specification original = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } GUARANTEE { G(req -> F "
        "grant); }");
    const std::multiset<int> skeleton =
        temporal_kinds(original.m_guarantee.front().m_formula);

    bool skeleton_changed = false;
    for (std::size_t seed = 0; seed < 40; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(original, rng, cfg);
        expect(mutated.m_guarantee.size() == 1,
               "temporal mutation: guarantee section shape is preserved");
        const Formula& formula = mutated.m_guarantee.front().m_formula;
        expect(!formula.to_string().empty(),
               "temporal mutation: mutated formula has a well-formed string "
               "form");
        if (temporal_kinds(formula) != skeleton) {
            skeleton_changed = true;
        }
    }
    expect(skeleton_changed,
           "temporal mutation: the temporal skeleton is altered for at least "
           "one seed");
}

// The temporal mutation rewrites one node and keeps the rest of the formula.
// In `G a & G c` a rewrite inside one conjunct keeps the other, and every rule
// at the root keeps one or both, so some conjunct survives verbatim.
TEST(test_temporal_mutation_rewrites_one_node) {
    Config cfg;
    cfg.tlsf.mutation.p_temporal = 1.0;
    cfg.mutation.p_monotone = 0.0;
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 0.0;
    const tlsf::Specification original =
        parse_main("INPUTS { a; } OUTPUTS { c; } GUARANTEE { G a & G c; }");
    const auto conjuncts =
        original.m_guarantee.front().m_formula.binary_children();
    if (!conjuncts.has_value()) {
        fail("one-node rewrite: the subject is binary");
    }
    const std::string left = conjuncts->first.to_string();
    const std::string right = conjuncts->second.to_string();
    for (std::size_t seed = 0; seed < 64; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const std::string mutated = tlsf_mutate(original, rng, cfg)
                                        .m_guarantee.front()
                                        .m_formula.to_string();
        expect(mutated.find(left) != std::string::npos ||
                   mutated.find(right) != std::string::npos,
               "one-node rewrite: a conjunct survives, got " + mutated);
    }
}

TEST(test_temporal_mutation_can_emit_an_implication) {
    // pick_binary_kind draws Implies since 2026-08-21. Case (3) of
    // mutate_temporal is the rule at any drawn binary node, Iff
    // included, so widening that draw is what puts `<->` → `->` in reach —
    // the sole ideal for ltl2dba-r-2, ltl2dba-theta-2 and ltl2dba27. Starting
    // from a biconditional with no implication anywhere in it, some seed must
    // produce one.
    Config cfg;
    cfg.tlsf.mutation.p_temporal = 1.0;
    cfg.mutation.p_monotone = 0.0;  // the monotone arm is offered ahead of it
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 0.0;
    const tlsf::Specification original =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(g <-> X r); }");
    expect(!contains_kind(original.m_guarantee.front().m_formula,
                          Formula::Kind::Implies),
           "implication draw: the input carries no implication to start with");

    expect_some_seed(
        40,
        [&](std::size_t seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification mutated = tlsf_mutate(original, rng, cfg);
            return contains_kind(mutated.m_guarantee.front().m_formula,
                                 Formula::Kind::Implies);
        },
        "implication draw: the temporal mutation emits an implication for "
        "at least one seed");
}

// Case (2d) of mutate_temporal is the arm firing at an atom or a unary node.
// It grafts a drawn anchor onto the child under a connective, and
// that menu draws an implication, so a guarded response -- the shape of every
// minimal guarantee weakening -- is one draw away at exactly the nodes where a
// guard has to be introduced.
//
// `G g` is the subject that isolates the graft: its child is an atom, and
// case (1) emits only an atom or a unary node, so pick_connective_kind is the
// sole source of a binary node anywhere in the result.
tlsf::Specification connective_subject() {
    return parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G g; }");
}

Config connective_config() {
    Config cfg;
    cfg.tlsf.mutation.p_temporal = 1.0;
    cfg.mutation.p_monotone = 0.0;  // the monotone arm is offered ahead of it
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 0.0;
    return cfg;
}

TEST(test_connective_graft_can_emit_an_implication) {
    const Config cfg = connective_config();
    const tlsf::Specification original = connective_subject();
    expect_some_seed(
        200,
        [&](std::size_t seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification mutated = tlsf_mutate(original, rng, cfg);
            const Formula& formula = mutated.m_guarantee.front().m_formula;
            const auto children = formula.binary_children();
            return formula.kind() == Formula::Kind::Implies &&
                   children.has_value() &&
                   children->first.kind() == Formula::Kind::Atom;
        },
        "connective draw: the case (2d) graft emits `anchor -> inner` for "
        "at least one seed");
}

// An appended assumption is a fairness property `G F <input>`, or, under
// p_conditional_assumption, a guarded `G(<guard> -> o <input>)` whose
// consequent carries F, X or no modality at all. The obliged literal is always
// an input.
TEST(test_add_assumption_forms) {
    tlsf::Specification spec;
    spec.m_inputs = {"req"};
    spec.m_outputs = {"grant"};
    spec.m_guarantee = {parse_main("INPUTS { req; } OUTPUTS { grant; } "
                                   "GUARANTEE { G (req -> F grant); }")
                            .m_guarantee.front()};
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        expect(mutated.m_assume.size() == 1,
               "add-assumption: exactly one assumption is appended");
        expect(mutated.m_guarantee == spec.m_guarantee,
               "add-assumption: guarantees are left untouched");
        const std::string text = mutated.m_assume.front().m_formula.to_string();
        const bool fairness = text == "G(F(req))" || text == "G(F(!(req)))";
        const bool guarded =
            text.rfind("G((", 0) == 0 && text.find("->") != std::string::npos;
        expect(fairness || guarded,
               "add-assumption: appended a fairness or guarded assumption");
    }
}

// The obliged literal is an input even though the guard may be an output:
// `G(<output> -> F <input>)` stays reachable and `G(<input> -> F <output>)`
// does not.
TEST(test_add_assumption_never_obliges_an_output) {
    tlsf::Specification spec;
    spec.m_inputs = {"req"};
    spec.m_outputs = {"grant"};
    spec.m_guarantee = {parse_main("INPUTS { req; } OUTPUTS { grant; } "
                                   "GUARANTEE { G (req -> F grant); }")
                            .m_guarantee.front()};
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    cfg.mutation.p_conditional_assumption = 1.0;
    for (std::size_t seed = 0; seed < 40; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        const std::string text = mutated.m_assume.front().m_formula.to_string();
        const std::size_t arrow = text.find("->");
        expect(arrow != std::string::npos,
               "add-assumption: p_conditional_assumption 1 draws the guarded "
               "form");
        expect(text.substr(arrow).find("grant") == std::string::npos,
               "add-assumption: the consequent is drawn from the inputs");
    }
}

// Clone-and-perturb: rather than the template's at-most-seven nodes, the
// appended assumption may be a copy of one the specification already holds,
// which ordinary mutation then edits. gyro-var2's single ideal is roughly a
// 29-node assumption mirroring the specification's own third one, and no
// template reaches that.
TEST(test_add_assumption_can_clone_an_existing_one) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } "
        "ASSUME { G (req -> F (!(req))); } "
        "GUARANTEE { G (req -> F grant); }");
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    cfg.tlsf.mutation.p_clone_assumption = 1.0;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        expect(mutated.m_assume.size() == 2,
               "clone-assumption: exactly one assumption is appended");
        expect(mutated.m_assume[1] == spec.m_assume[0],
               "clone-assumption: the appended assumption copies a live one");
        expect(mutated.m_guarantee == spec.m_guarantee,
               "clone-assumption: guarantees are left untouched");
    }
}

// With no input the template has nothing to oblige. With no live ASSUME
// conjunct either, the operator is not offered and costs no draw; with one,
// the clone stands in on every call.
TEST(test_add_assumption_without_inputs) {
    tlsf::Specification spec;
    spec.m_outputs = {"grant"};
    spec.m_guarantee = {parse_main("INPUTS { req; } OUTPUTS { grant; } "
                                   "GUARANTEE { G (F grant); }")
                            .m_guarantee.front()};
    const auto draws = [](const tlsf::Specification& subject, double p_add) {
        Config cfg;
        cfg.mutation.p_add_assumption = p_add;
        std::size_t n_draws = 0;
        const RandomSource source([&n_draws](std::size_t /*bound*/) {
            ++n_draws;
            return std::size_t{0};
        });
        const tlsf::Specification mutated = tlsf_mutate(subject, source, cfg);
        return std::make_pair(n_draws, mutated);
    };
    const auto at_zero = draws(spec, 0.0);
    const auto at_one = draws(spec, 1.0);
    expect(at_one.first == at_zero.first && at_one.second == at_zero.second,
           "add-assumption: with no input and nothing to clone, no draw is "
           "spent");

    tlsf::Specification with_assume = spec;
    with_assume.m_assume = {tlsf::SectionEntry(Formula("G(F(grant))"))};
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const tlsf::Specification mutated =
            tlsf_mutate(with_assume, make_random_source_from_seed(seed), cfg);
        expect(mutated.m_assume.size() == 2 &&
                   mutated.m_assume[1] == with_assume.m_assume[0],
               "add-assumption: with no input the clone stands in");
    }
}

// Nothing live to copy, so the template stands in rather than the operator
// becoming a no-op.
TEST(test_clone_assumption_falls_back_to_the_template) {
    tlsf::Specification spec;
    spec.m_inputs = {"req"};
    spec.m_outputs = {"grant"};
    spec.m_guarantee = {parse_main("INPUTS { req; } OUTPUTS { grant; } "
                                   "GUARANTEE { G (req -> F grant); }")
                            .m_guarantee.front()};
    spec.m_assume = {tlsf::SectionEntry(Formula("req"), /*removed=*/true)};
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    cfg.tlsf.mutation.p_clone_assumption = 1.0;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        expect(mutated.m_assume.size() == 2,
               "clone-assumption: the template appends when nothing is live");
        expect(!mutated.m_assume[1].m_removed,
               "clone-assumption: a tombstone is never resurrected as a copy");
        expect(mutated.m_assume[1].m_formula.to_string() != "req",
               "clone-assumption: the appended assumption is the template's, "
               "not the tombstoned conjunct");
    }
}

// The mirror of add-assumption, and what makes the eight drop-* ideals
// reachable. The deleted conjunct keeps its slot: the similarity objectives
// pair conjuncts by position, so erasing it would start comparing the
// candidate's remaining conjuncts against unrelated ones of the original.
TEST(test_remove_guarantee_tombstones_in_place) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } "
        "ASSERT { !(grant); } "
        "GUARANTEE { G (req -> F grant); }");
    Config cfg;
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 1.0;
    bool saw_assert_deleted = false;
    bool saw_guarantee_deleted = false;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        expect(mutated.m_assert.size() == spec.m_assert.size() &&
                   mutated.m_guarantee.size() == spec.m_guarantee.size(),
               "remove-guarantee: sections keep their size");
        expect(tlsf::count_live_guarantees(mutated) == 1,
               "remove-guarantee: exactly one guarantee-side conjunct goes");
        saw_assert_deleted =
            saw_assert_deleted || mutated.m_assert.front().m_removed;
        saw_guarantee_deleted =
            saw_guarantee_deleted || mutated.m_guarantee.front().m_removed;
        expect(mutated.to_ltl().find("!(grant)") == std::string::npos ||
                   !mutated.m_assert.front().m_removed,
               "remove-guarantee: a deleted conjunct leaves the lowering");
    }
    expect(saw_assert_deleted && saw_guarantee_deleted,
           "remove-guarantee: the draw reaches both guarantee-side sections");
}

TEST(test_remove_guarantee_keeps_the_last_live_conjunct) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } "
        "GUARANTEE { G (req -> F grant); }");
    Config cfg;
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 1.0;
    for (std::size_t seed = 0; seed < 10; ++seed) {
        const tlsf::Specification mutated =
            tlsf_mutate(spec, make_random_source_from_seed(seed), cfg);
        expect(tlsf::count_live_guarantees(mutated) == 1,
               "remove-guarantee: the only guarantee conjunct is never "
               "deleted");
    }
}

TEST(test_add_assumption_can_reference_output) {
    // The appended assumption's guard draws from inputs ∪ outputs, so the
    // output atom is reachable over a range of seeds.
    // The well-separation check at the final gate, not a syntactic ban, is
    // what then rejects any not-well-separated result.
    tlsf::Specification spec;
    spec.m_inputs = {"req"};
    spec.m_outputs = {"grant"};
    spec.m_guarantee = {parse_main("INPUTS { req; } OUTPUTS { grant; } "
                                   "GUARANTEE { G (req -> F grant); }")
                            .m_guarantee.front()};
    Config cfg;
    cfg.mutation.p_add_assumption = 1.0;
    bool saw_output = false;
    for (std::size_t seed = 0; seed < 60; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
        expect(mutated.m_assume.size() == 1,
               "add-assumption(output): exactly one assumption is appended");
        if (mutated.m_assume.front().m_formula.to_string().find("grant") !=
            std::string::npos) {
            saw_output = true;
        }
    }
    expect(saw_output,
           "add-assumption(output): the output atom is reachable in an "
           "assumption");
}

TEST(test_assumption_rewrite_can_reference_output) {
    // An assumption-side *rewrite* (not just the add-assumption action) may
    // draw an output atom, so an output-referencing
    // assumption can be reshaped instead of having its output overwritten. This
    // is what lets a G F <output> or G(c -> F <output>) grow a weak-until
    // hold-until form over successive generations.
    Config cfg;
    cfg.mutation.p_add_assumption = 0.0;  // isolate the rewrite path
    cfg.mutation.p_remove_guarantee = 0.0;
    tlsf::Specification spec;
    spec.m_inputs = {"a", "c"};
    spec.m_outputs = {"bout"};
    spec.m_assume = {Formula("a")};
    // No guarantee-side formulae, so every mutation falls to the assumption
    // side, whose atom pool includes the outputs.
    expect_some_seed(
        60,
        [&](std::size_t seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
            return mutated.m_assume.front().m_formula.to_string().find(
                       "bout") != std::string::npos;
        },
        "mutation: an assumption-side rewrite can introduce an output atom");
}

TEST(test_weak_until_over_output_is_reachable) {
    // A weak-until (hold-until) assumption over an output does not need a
    // dedicated new operator: the temporal mutation already emits W, and the
    // assumption-side pool keeps the output atom
    // through a rewrite. Starting from the kind of fairness assumption
    // tlsf_add_assumption creates (G(r -> F g)), a temporal rewrite can yield
    // an assumption with a `... W ...` node referencing the output g.
    Config cfg;
    cfg.mutation.p_add_assumption = 0.0;  // isolate the rewrite path
    cfg.mutation.p_remove_guarantee = 0.0;
    cfg.tlsf.mutation.p_assumption = 1.0;  // always mutate the assumption side
    cfg.tlsf.mutation.p_temporal =
        1.0;  // always the temporal (skeleton) rewrite
    cfg.mutation.p_monotone =
        0.0;  // which the monotone arm is offered ahead of
    tlsf::Specification seed_spec;
    seed_spec.m_inputs = {"r"};
    seed_spec.m_outputs = {"g"};
    seed_spec.m_assume = {parse_main("INPUTS { r; } OUTPUTS { g; } "
                                     "ASSUME { G (r -> F g); }")
                              .m_assume.front()};
    expect_some_seed(
        200,
        [&](std::size_t seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            tlsf::Specification current = seed_spec;
            for (int step = 0; step < 6; ++step) {
                current = tlsf_mutate(current, rng, cfg);
                for (const tlsf::SectionEntry& entry : current.m_assume) {
                    const std::string text = entry.m_formula.to_string();
                    if (text.find(") W (") != std::string::npos &&
                        text.find('g') != std::string::npos) {
                        return true;
                    }
                }
            }
            return false;
        },
        "mutation: a weak-until assumption over an output is reachable by "
        "temporal mutation of a fairness assumption");
}

tlsf::Specification globally(const std::vector<std::string>& atoms) {
    tlsf::Specification spec;
    spec.m_inputs = {"r"};
    spec.m_outputs = {"g"};
    for (const std::string& atom : atoms) {
        spec.m_guarantee.emplace_back(
            Formula::make_unary(Formula::Kind::Globally, Formula(atom)));
    }
    return spec;
}

// The point of the operator: the donor conjunct is drawn from anywhere on
// parent B's side, so material can move between slots. Under the index-for-
// index crossover this replaced, slot 0 could only ever see parent B's slot 0.
TEST(test_crossover_grafts_across_slots) {
    const tlsf::Specification parent_a = globally({"r", "g"});
    const tlsf::Specification parent_b = globally({"!(r)", "!(g)"});

    bool saw_cross_slot = false;
    for (std::size_t seed = 0; seed < 60; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification child =
            tlsf_crossover(parent_a, parent_b, rng);
        expect(child.m_guarantee.size() == 2,
               "crossover: section sizes are preserved");
        expect(child.m_inputs == parent_a.m_inputs &&
                   child.m_outputs == parent_a.m_outputs,
               "crossover: signals are inherited from the first parent");
        std::size_t changed = 0;
        for (std::size_t i = 0; i < child.m_guarantee.size(); ++i) {
            if (!(child.m_guarantee[i] == parent_a.m_guarantee[i])) {
                ++changed;
            }
        }
        expect(changed <= 1, "crossover: at most one conjunct per side merges");
        // G(!(g)) is parent B's slot 1; finding it grafted into slot 0 is only
        // possible with a cross-slot donor.
        if (child.m_guarantee[0].m_formula.to_string().find("!(g)") !=
            std::string::npos) {
            saw_cross_slot = true;
        }
    }
    expect(saw_cross_slot,
           "crossover: a donor from a different slot reaches the target slot");
}

// Section sizes no longer have to match. The offspring keeps parent A's shape
// however long parent B's side is, so an individual that has gained an
// assumption can still breed -- which under index-for-index crossover it could
// not.
TEST(test_crossover_accepts_mismatched_shape) {
    const tlsf::Specification parent_a = globally({"r"});
    const tlsf::Specification parent_b = globally({"!(r)", "!(g)"});

    bool saw_change = false;
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification child =
            tlsf_crossover(parent_a, parent_b, rng);
        expect(child.m_guarantee.size() == 1,
               "crossover: the offspring keeps the first parent's shape");
        saw_change = saw_change || !(child == parent_a);
    }
    expect(saw_change,
           "crossover: parents of different section sizes still breed");
}

TEST(test_crossover_mismatched_signals_returns_first) {
    const tlsf::Specification parent_a = globally({"r"});
    tlsf::Specification parent_b = globally({"!(r)"});
    parent_b.m_inputs = {"other"};

    const RandomSource rng = make_random_source_from_seed(1);
    const tlsf::Specification child = tlsf_crossover(parent_a, parent_b, rng);
    expect(child == parent_a,
           "crossover: mismatched signals return the first parent unchanged");
}

// Deletion is mutation's move alone, on both sides: a tombstoned slot of
// parent A is never a target, and a tombstoned conjunct of parent B is never a
// donor -- crossover would otherwise breed from content its parent threw away.
TEST(test_crossover_skips_deleted_conjuncts) {
    tlsf::Specification parent_a = globally({"r", "g"});
    parent_a.m_guarantee[0].m_removed = true;
    tlsf::Specification parent_b = globally({"!(r)", "!(g)"});
    parent_b.m_guarantee[1].m_removed = true;

    for (std::size_t seed = 0; seed < 40; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification child =
            tlsf_crossover(parent_a, parent_b, rng);
        expect(child.m_guarantee[0] == parent_a.m_guarantee[0],
               "crossover: a deleted slot is never the target of a merge");
        expect(
            child.m_guarantee[0].m_removed && !child.m_guarantee[1].m_removed,
            "crossover: the removal flags are the first parent's");
        expect(child.m_guarantee[1].m_formula.to_string().find("!(g)") ==
                   std::string::npos,
               "crossover: a deleted conjunct is never a donor");
    }
}

bool has_temporal(const Formula& formula) {
    switch (formula.kind()) {
        case Formula::Kind::Next:
        case Formula::Kind::Eventually:
        case Formula::Kind::Globally:
        case Formula::Kind::Until:
        case Formula::Kind::Release:
        case Formula::Kind::WeakUntil:
            return true;
        case Formula::Kind::Atom:
        case Formula::Kind::Not:
        case Formula::Kind::And:
        case Formula::Kind::Or:
        case Formula::Kind::Implies:
        case Formula::Kind::Iff:
            break;
    }
    if (const auto child = formula.unary_child(); child.has_value()) {
        return has_temporal(*child);
    }
    if (const auto children = formula.binary_children(); children.has_value()) {
        return has_temporal(children->first) || has_temporal(children->second);
    }
    return false;
}

// INITIALLY and PRESET must stay propositional. Before the fix the join
// under U or W put a temporal operator there; the operators fuzzer found it.
// Only the initial sections are live, so every merge targets one.
TEST(test_crossover_keeps_initial_sections_propositional) {
    const tlsf::Specification parent_a = parse_main(
        "INPUTS { r; s; } OUTPUTS { g; h; } "
        "INITIALLY { r; } PRESET { g; }");
    const tlsf::Specification parent_b = parse_main(
        "INPUTS { r; s; } OUTPUTS { g; h; } "
        "INITIALLY { !s; } PRESET { !h; }");

    bool saw_join = false;
    for (std::size_t seed = 0; seed < 200; ++seed) {
        const RandomSource rng = make_random_source_from_seed(seed);
        const tlsf::Specification child =
            tlsf_crossover(parent_a, parent_b, rng);
        for (const tlsf::Section* section :
             {&child.m_initially, &child.m_preset}) {
            for (const tlsf::SectionEntry& entry : *section) {
                expect(!has_temporal(entry.m_formula),
                       "crossover: INITIALLY and PRESET stay propositional");
                const Formula::Kind kind = entry.m_formula.kind();
                saw_join = saw_join || kind == Formula::Kind::Implies ||
                           kind == Formula::Kind::Iff;
            }
        }
    }
    expect(saw_join,
           "crossover: an initial section joins under an implication or a "
           "biconditional");
}

TEST(test_end_to_end_evolution) {
    Config cfg;
    cfg.genetic.population_size = 4;
    cfg.model_counting.default_bound = 3;
    cfg.runtime.parallel = 1;
    cfg.genetic.crossover_rate = 0.5;
    cfg.genetic.mutation_rate = 1.0;

    // A Mealy spec requiring the output to predict the next input:
    // unrealizable.
    const tlsf::Specification original =
        parse_main("INPUTS { r; } OUTPUTS { g; } GUARANTEE { G(g <-> X r); }");
    const auto fitness = tlsf_get_fitness_function(original, cfg);

    const std::size_t target_size = 4;
    const std::vector<tlsf::Specification> seed_pop(target_size, original);
    std::vector<Scored<tlsf::Specification>> population =
        score_population(cfg.runtime, seed_pop, fitness);

    const std::vector<FilterFunctionT<tlsf::Specification>> filters = {
        make_dedup_filter<tlsf::Specification>(),
        correctness_filter<tlsf::Specification>("vacuity", global_sat_checker(),
                                                global_real_checker())};

    for (std::size_t generation = 0; generation < 2; ++generation) {
        const RandomSource rng = make_random_source_from_seed(generation + 1);
        population =
            evolve_generation(cfg, population, target_size,
                              /*elitism_size=*/0, fitness, filters, rng);
        expect(population.size() == target_size,
               "end-to-end: each generation returns target_size offspring");
        for (const Scored<tlsf::Specification>& scored : population) {
            expect(
                std::isfinite(scored.fitness) && scored.fitness >= 0.0 &&
                    scored.fitness <= 1.0,
                "end-to-end: every offspring has a finite fitness in [0, 1]");
        }
    }
}

// `F a & (F b & (F a & ...))`, @p depth conjunctions deep: a guarantee as
// deep as it is wide, built without the recursion parsing it would take.
Formula deep_guarantee(std::size_t depth) {
    const Formula eventually_a =
        Formula::make_unary(Formula::Kind::Eventually, Formula::make_atom("a"));
    const Formula eventually_b =
        Formula::make_unary(Formula::Kind::Eventually, Formula::make_atom("b"));
    Formula::Builder out;
    for (std::size_t index = 0; index <= depth; ++index) {
        out.push(index % 2 == 0 ? eventually_a : eventually_b);
    }
    for (std::size_t index = 0; index < depth; ++index) {
        out.binary(Formula::Kind::And);
    }
    return out.pop();
}

// Both mutation rewrites and the graft recursed once per level and rebuilt
// every level with copies of its operands, which overflowed a small stack and
// cost O(n * d). They now walk on explicit stacks and build on one arena.
TEST(test_mutation_and_crossover_survive_a_deep_guarantee) {
    constexpr std::size_t k_depth = 20000;
    tlsf::Specification spec =
        parse_main("INPUTS { a; } OUTPUTS { b; } GUARANTEE { b; }");
    spec.m_guarantee.front().m_formula = deep_guarantee(k_depth);
    tlsf::Specification donor = spec;
    donor.m_guarantee.front().m_formula = deep_guarantee(k_depth / 2);
    const std::size_t size = spec.m_guarantee.front().m_formula.n_subformulae();
    run_on_small_stack(std::size_t{256} * 1024, [&] {
        for (const double p_temporal : {0.0, 1.0}) {
            Config cfg;
            cfg.tlsf.mutation.p_temporal = p_temporal;
            cfg.mutation.p_monotone = 0.0;
            for (std::size_t seed = 0; seed < 4; ++seed) {
                const RandomSource rng = make_random_source_from_seed(seed);
                const tlsf::Specification mutated = tlsf_mutate(spec, rng, cfg);
                expect(mutated.m_guarantee.size() == 1,
                       "deep mutation: the guarantee survives");
                if (p_temporal == 0.0) {
                    expect(
                        mutated.m_guarantee.front().m_formula.n_subformulae() >=
                            size / 2,
                        "deep mutation: the temporal skeleton is kept");
                }
            }
        }
        for (std::size_t seed = 0; seed < 4; ++seed) {
            const RandomSource rng = make_random_source_from_seed(seed);
            const tlsf::Specification child = tlsf_crossover(spec, donor, rng);
            expect(child.m_guarantee.size() == 1,
                   "deep crossover: the guarantee survives");
        }
    });
}

// Three GUARANTEE conjuncts and one ASSUME conjunct, for blame narrowing.
tlsf::Specification blame_subject() {
    tlsf::Specification spec;
    spec.m_inputs = {"a"};
    spec.m_outputs = {"b"};
    spec.m_assume = {Formula("G F a")};
    spec.m_guarantee = {Formula("G b"), Formula("G (a -> b)"),
                        Formula("G F b")};
    return spec;
}

Config blame_config(double p_assumption) {
    Config cfg;
    cfg.mutation.blame_targeted_slots = true;
    cfg.mutation.p_add_assumption = 0.0;
    cfg.mutation.p_remove_guarantee = 0.0;
    cfg.tlsf.mutation.p_assumption = p_assumption;
    return cfg;
}

TEST(test_blame_mutates_only_the_refused_guarantee) {
    const tlsf::Specification spec = blame_subject();
    const Config cfg = blame_config(0.0);
    ParentContextT<tlsf::Specification> parent;
    parent.status = 1.0 / 3.0;
    parent.refused_guarantees = {1};
    bool reached = false;
    for (std::size_t seed = 0; seed < 40; ++seed) {
        const tlsf::Specification mutated =
            tlsf_mutate(spec, make_random_source_from_seed(seed), cfg, &parent);
        expect(mutated.m_guarantee[0] == spec.m_guarantee[0] &&
                   mutated.m_guarantee[2] == spec.m_guarantee[2],
               "blame: seed " + std::to_string(seed) +
                   " rewrote a guarantee the walk kept");
        reached = reached || !(mutated.m_guarantee[1] == spec.m_guarantee[1]);
    }
    expect(reached, "blame: the refused guarantee should be rewritten");
}

TEST(test_blame_mutates_only_slots_off_the_original) {
    const tlsf::Specification original = blame_subject();
    tlsf::Specification spec = original;
    spec.m_guarantee[2] = Formula("F b");
    ParentContextT<tlsf::Specification> parent;
    parent.status = 1.0;
    parent.realizable = true;
    parent.original = &original;
    // Under p_assumption = 1 the drawn side holds no slot off the original,
    // so the narrowing takes the guarantee side.
    for (const double p_assumption : {0.0, 1.0}) {
        const Config cfg = blame_config(p_assumption);
        for (std::size_t seed = 0; seed < 40; ++seed) {
            const tlsf::Specification mutated = tlsf_mutate(
                spec, make_random_source_from_seed(seed), cfg, &parent);
            expect(mutated.m_assume == spec.m_assume &&
                       mutated.m_guarantee[0] == spec.m_guarantee[0] &&
                       mutated.m_guarantee[1] == spec.m_guarantee[1],
                   "blame: seed " + std::to_string(seed) +
                       " rewrote a slot equal to the original's");
        }
    }
}

// A subject whose ASSERT is locked, as the Spectra reader locks an integer's
// range, beside one unlocked guarantee.
tlsf::Specification locked_subject() {
    tlsf::Specification spec = parse_main(
        "INPUTS { req; } OUTPUTS { grant; busy; } "
        "ASSUME { G F req; } "
        "ASSERT { !(grant && busy); } "
        "GUARANTEE { G (req -> F grant); }");
    spec.m_assert[0].m_locked = true;
    return spec;
}

TEST(test_mutation_never_touches_a_locked_conjunct) {
    const tlsf::Specification spec = locked_subject();
    for (const double p_remove : {0.0, 1.0}) {
        Config cfg;
        cfg.mutation.p_add_assumption = 0.0;
        cfg.mutation.p_remove_guarantee = p_remove;
        for (std::size_t seed = 0; seed < 60; ++seed) {
            const tlsf::Specification mutated =
                tlsf_mutate(spec, make_random_source_from_seed(seed), cfg);
            expect(mutated.m_assert[0] == spec.m_assert[0],
                   "lock: seed " + std::to_string(seed) +
                       " rewrote or removed a locked conjunct");
            expect(!mutated.m_guarantee[0].m_removed,
                   "lock: the last unlocked guarantee was removed");
        }
    }
}

TEST(test_crossover_never_touches_a_locked_conjunct) {
    const tlsf::Specification parent_a = locked_subject();
    tlsf::Specification parent_b = locked_subject();
    parent_b.m_assert[0] = tlsf::SectionEntry(Formula("busy"), false, true);
    for (std::size_t seed = 0; seed < 40; ++seed) {
        const tlsf::Specification child = tlsf_crossover(
            parent_a, parent_b, make_random_source_from_seed(seed));
        expect(child.m_assert[0] == parent_a.m_assert[0],
               "lock: a locked conjunct was the target of a merge");
        expect(child.m_guarantee[0].m_formula.to_string().find("busy") ==
                   std::string::npos,
               "lock: a locked conjunct was a donor");
    }
}

TEST(test_simplify_leaves_a_locked_conjunct) {
    tlsf::Specification spec = parse_main(
        "INPUTS { req; } OUTPUTS { grant; } "
        "ASSERT { grant && true; } GUARANTEE { grant && true; }");
    spec.m_assert[0].m_locked = true;
    const tlsf::Specification simplified = tlsf_simplify(spec);
    expect(simplified.m_assert[0] == spec.m_assert[0],
           "lock: simplify rewrote a locked conjunct");
    expect(!(simplified.m_guarantee[0] == spec.m_guarantee[0]),
           "lock: simplify should still rewrite an unlocked conjunct");
}

TEST(test_lock_joins_identity) {
    const tlsf::Specification locked = locked_subject();
    tlsf::Specification unlocked = locked;
    unlocked.m_assert[0].m_locked = false;
    expect(!(locked == unlocked), "lock: the flag is part of equality");
    expect(unlocked.m_assert[0] < locked.m_assert[0],
           "lock: an unlocked entry orders before its locked twin");
    expect(std::hash<tlsf::Specification>{}(locked) !=
               std::hash<tlsf::Specification>{}(unlocked),
           "lock: the flag is part of the hash");
}

}  // namespace
