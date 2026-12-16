// The PSP operators: the order moves (steps_towards, the count chain,
// with_slot_count), the per-slot mutator, crossover, the gutting flag on the
// output, and the determinism of a short run of the breeding operators.

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "fitness/function.hpp"
#include "fitness/semantic_similarity.hpp"
#include "genetic/order_step.hpp"
#include "genetic/random_source.hpp"
#include "genetic/scored.hpp"
#include "prop_formula.hpp"
#include "psp/fitness.hpp"
#include "psp/implication.hpp"
#include "psp/mutation.hpp"
#include "psp/order_moves.hpp"
#include "psp/ordered_language.hpp"
#include "psp/pipeline.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "psp_operators";

using psp::PspScopeKind;
using psp::Requirement;
using psp::RequirementField;
using psp::Specification;

Requirement bounded_response(std::size_t count, const std::string& target,
                             const std::string& opener = "start",
                             const std::string& closer = "stop") {
    return {psp::pattern::BoundedResponse{count},
            PspScopeKind::AfterUntil,
            Formula("req"),
            Formula(target),
            Formula(opener),
            Formula(closer)};
}

// examples/psp-arbiter: two bounded responses that conflict under one
// assumption.
Specification arbiter() {
    return Specification(
        {Requirement(psp::pattern::Universality{}, PspScopeKind::Globally,
                     std::nullopt, Formula("!(start & stop)"))},
        {bounded_response(1, "grant"), bounded_response(1, "!grant")},
        {"req", "start", "stop"}, {"grant"});
}

Specification with_guarantee(const Specification& spec, std::size_t slot,
                             Requirement req) {
    Specification out = spec;
    out.m_guarantees[slot] = std::move(req);
    return Specification(out.m_assumptions, out.m_guarantees, out.m_in_atoms,
                         out.m_out_atoms);
}

// A RandomSource that counts its draws and answers 0 to each.
RandomSource counting_source(std::size_t& n_draws) {
    return RandomSource([&n_draws](std::size_t /*upper_bound*/) {
        ++n_draws;
        return std::size_t{0};
    });
}

Config psp_arms_off() {
    Config cfg;
    cfg.psp.p_pattern = 0.0;
    cfg.psp.p_scope_kind = 0.0;
    cfg.psp.p_count = 0.0;
    cfg.psp.p_p = 0.0;
    cfg.psp.p_s = 0.0;
    cfg.psp.p_q = 0.0;
    cfg.psp.p_r = 0.0;
    cfg.psp.p_t = 0.0;
    cfg.psp.p_z = 0.0;
    return cfg;
}

TEST(psp_count_chain_runs_from_one_count_to_the_other) {
    expect(psp::count_chain(1, 4) == std::vector<std::size_t>{2, 3, 4},
           "count_chain: ascending, the destination last");
    expect(psp::count_chain(4, 1) == std::vector<std::size_t>{3, 2, 1},
           "count_chain: descending, the destination last");
    expect(psp::count_chain(2, 2).empty(), "count_chain: empty when equal");
}

TEST(psp_steps_towards_move_a_count_back) {
    const Specification original = arbiter();
    // Bounded response weakens as its count grows, so count 3 is weaker.
    const Specification current =
        with_guarantee(original, 0, bounded_response(3, "grant"));
    const std::vector<psp::Step> steps = psp::steps_towards(current, original);
    expect(!steps.empty(), "steps_towards: a weakened count has a step back");
    for (const psp::Step& step : steps) {
        expect(
            psp::classify_move(current, step.m_result) == MoveOrder::Stronger,
            "steps_towards: every step is proved stronger");
    }
    const auto pattern_step =
        std::find_if(steps.begin(), steps.end(), [](const psp::Step& step) {
            return step.m_field == RequirementField::Pattern;
        });
    expect(pattern_step != steps.end(),
           "steps_towards: the count moves as a pattern step");
    if (pattern_step != steps.end()) {
        expect(psp::count_step_chain(current, *pattern_step) ==
                   std::vector<std::size_t>{2, 1},
               "count_step_chain: the counts the step crosses, from 3 to 1");
        const std::optional<Specification> halfway = psp::with_slot_count(
            current, StepSide::Guarantee, pattern_step->m_slot, 2);
        expect(halfway.has_value() &&
                   halfway->m_guarantees[0] == bounded_response(2, "grant"),
               "with_slot_count: sets one count, proved stronger");
    }
    expect(
        !psp::with_slot_count(original, StepSide::Guarantee, 0, 3).has_value(),
        "with_slot_count: refuses a count that weakens");
}

TEST(psp_steps_towards_restore_and_drop) {
    const Specification original = arbiter();
    Specification removed = original;
    removed.m_guarantees[1].m_removed = true;
    const std::vector<psp::Step> restore =
        psp::steps_towards(removed, original);
    expect(std::any_of(restore.begin(), restore.end(),
                       [&original](const psp::Step& step) {
                           return step.m_kind == StepKind::Restore &&
                                  step.m_result == original;
                       }),
           "steps_towards: a tombstoned guarantee is restored");

    Specification added = original;
    added.m_assumptions.emplace_back(psp::pattern::Universality{},
                                     PspScopeKind::Globally, std::nullopt,
                                     Formula("!req"));
    const std::vector<psp::Step> drop = psp::steps_towards(added, original);
    expect(std::any_of(drop.begin(), drop.end(),
                       [&original](const psp::Step& step) {
                           return step.m_kind == StepKind::DropAssumption &&
                                  step.m_result == original;
                       }),
           "steps_towards: an appended assumption is dropped");
}

// Slots pair by index, so the constructor keeps every tombstone, even two
// equal ones, while it still merges a repeated live requirement.
TEST(psp_constructor_keeps_equal_tombstones) {
    const Specification original = arbiter();
    Requirement tombstone = original.m_guarantees[0];
    tombstone.m_removed = true;
    const Requirement last = original.m_guarantees[1];
    const Specification kept(original.m_assumptions,
                             {tombstone, tombstone, last}, original.m_in_atoms,
                             original.m_out_atoms);
    expect(kept.m_guarantees.size() == 3 && kept.m_guarantees[2] == last,
           "constructor: two equal tombstones keep both slots");
    const Specification merged(original.m_assumptions, {last, last},
                               original.m_in_atoms, original.m_out_atoms);
    expect(merged.m_guarantees.size() == 1,
           "constructor: a repeated live requirement is still merged");
}

// Eq. 8 of the paper, as on FRETISH and TLSF: the semantic score is a mean over
// every slot of either side. An unchanged slot scores 1 with no model count,
// and an added assumption or a guarantee removed on one side alone scores 0.
TEST(psp_semantic_terms_count_every_slot) {
    const Specification original = arbiter();
    const SemanticTerms same =
        psp::semantic_similarity_terms(original, original, 4);
    expect(same.m_n_slots == 3 && same.m_fixed_sum == 3.0 &&
               same.m_counted.empty(),
           "semantic terms: an unchanged specification scores 1 per slot");

    Specification added = original;
    added.m_assumptions.emplace_back(psp::pattern::Universality{},
                                     PspScopeKind::Globally, std::nullopt,
                                     Formula("!req"));
    const SemanticTerms gained =
        psp::semantic_similarity_terms(added, original, 4);
    expect(gained.m_n_slots == 4 && gained.m_fixed_sum == 3.0 &&
               gained.m_counted.empty(),
           "semantic terms: an added assumption is a slot scoring 0");

    Specification removed = original;
    removed.m_guarantees[1].m_removed = true;
    const SemanticTerms lost =
        psp::semantic_similarity_terms(removed, original, 4);
    expect(lost.m_n_slots == 3 && lost.m_fixed_sum == 2.0 &&
               lost.m_counted.empty(),
           "semantic terms: a guarantee removed on one side scores 0");

    const SemanticTerms changed = psp::semantic_similarity_terms(
        with_guarantee(original, 0, bounded_response(2, "grant")), original, 4);
    expect(changed.m_n_slots == 3 && changed.m_fixed_sum == 2.0 &&
               changed.m_counted.size() == 1,
           "semantic terms: a changed live pair is one counted term");
}

TEST(psp_mutator_draws_nothing_with_every_arm_off) {
    const Specification spec = arbiter();
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    std::size_t n_draws = 0;
    const RandomSource source = counting_source(n_draws);
    const Config cfg = psp_arms_off();
    bool free_rewrite = false;
    const Requirement out =
        psp::mutate_requirement(spec.m_guarantees[0], pools, Direction::Weaken,
                                source, cfg, &free_rewrite);
    expect(n_draws == 0, "mutate_requirement: an arm at 0 costs no draw");
    expect(out == spec.m_guarantees[0],
           "mutate_requirement: no arm on leaves the slot alone");
    expect(!free_rewrite, "mutate_requirement: no arm on rewrites nothing");
}

TEST(psp_mutator_count_arm_weakens_by_count) {
    const Specification spec = arbiter();
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    Config cfg = psp_arms_off();
    cfg.psp.p_count = 1.0;
    for (std::size_t seed = 0; seed < 8; ++seed) {
        const RandomSource source = make_random_source_from_seed(seed);
        const Requirement out =
            psp::mutate_requirement(spec.m_guarantees[0], pools,
                                    Direction::Weaken, source, cfg, nullptr);
        expect(psp::requirement_implies(spec.m_guarantees[0], out),
               "mutate_requirement: a weakening count move is implied");
        expect(psp::pattern_count(out.m_pattern).value_or(0) > 1,
               "mutate_requirement: bounded response weakens upwards");
    }
}

// Minimum duration strengthens as its count grows, so a weakening count move
// lowers it and a strengthening one raises it.
TEST(psp_mutator_count_arm_moves_min_duration_down_to_weaken) {
    const Requirement req(psp::pattern::MinDuration{2}, PspScopeKind::Globally,
                          Formula("grant"), std::nullopt);
    const Specification spec({}, {req}, {"req"}, {"grant"});
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    Config cfg = psp_arms_off();
    cfg.psp.p_count = 1.0;
    for (std::size_t seed = 0; seed < 8; ++seed) {
        const Requirement weaker = psp::mutate_requirement(
            req, pools, Direction::Weaken, make_random_source_from_seed(seed),
            cfg, nullptr);
        expect(psp::pattern_count(weaker.m_pattern) == std::size_t{1},
               "mutate_requirement: minimum duration weakens downwards");
        expect(psp::requirement_implies(req, weaker),
               "mutate_requirement: a weakening count move is implied");
        const Requirement stronger = psp::mutate_requirement(
            req, pools, Direction::Strengthen,
            make_random_source_from_seed(seed), cfg, nullptr);
        expect(psp::pattern_count(stronger.m_pattern).value_or(0) > 2,
               "mutate_requirement: minimum duration strengthens upwards");
        expect(psp::requirement_implies(stronger, req),
               "mutate_requirement: a strengthening count move implies");
    }
}

TEST(psp_mutator_donates_the_fields_a_move_newly_reads) {
    // Universality reads S alone and the globally scope neither Q nor R, so
    // any move to a pattern that reads P, or to a scope that reads Q or R,
    // must take that field from the pool.
    const Specification spec(
        {},
        {Requirement(psp::pattern::Universality{}, PspScopeKind::Globally,
                     std::nullopt, Formula("grant"))},
        {"req", "start", "stop"}, {"grant"});
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    Config cfg = psp_arms_off();
    cfg.psp.p_pattern = 1.0;
    cfg.psp.p_scope_kind = 1.0;
    std::size_t n_changed = 0;
    for (std::size_t seed = 0; seed < 16; ++seed) {
        const RandomSource source = make_random_source_from_seed(seed);
        const Requirement out =
            psp::mutate_requirement(spec.m_guarantees[0], pools,
                                    Direction::Weaken, source, cfg, nullptr);
        if (out.m_scope != PspScopeKind::Globally ||
            !std::holds_alternative<psp::pattern::Universality>(
                out.m_pattern)) {
            ++n_changed;
        }
        expect(out.m_s.has_value(), "mutate_requirement: S stays read");
        const bool reads_q = out.m_scope == PspScopeKind::After ||
                             out.m_scope == PspScopeKind::Between ||
                             out.m_scope == PspScopeKind::AfterUntil;
        const bool reads_r = out.m_scope == PspScopeKind::Before ||
                             out.m_scope == PspScopeKind::Between ||
                             out.m_scope == PspScopeKind::AfterUntil;
        expect(out.m_q.has_value() == reads_q,
               "mutate_requirement: Q is set exactly when the scope reads it");
        expect(out.m_r.has_value() == reads_r,
               "mutate_requirement: R is set exactly when the scope reads it");
    }
    expect(n_changed > 0, "mutate_requirement: the pattern or scope moves");
}

TEST(psp_mutator_monotone_rewrite_follows_polarity) {
    const Specification spec = arbiter();
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    Config cfg = psp_arms_off();
    cfg.psp.p_s = 1.0;
    cfg.mutation.p_monotone = 1.0;
    std::size_t n_moved = 0;
    for (std::size_t seed = 0; seed < 16; ++seed) {
        const RandomSource source = make_random_source_from_seed(seed);
        const Requirement out =
            psp::mutate_requirement(spec.m_guarantees[0], pools,
                                    Direction::Weaken, source, cfg, nullptr);
        expect(out.m_pattern == spec.m_guarantees[0].m_pattern &&
                   out.m_scope == spec.m_guarantees[0].m_scope,
               "mutate_requirement: the S arm moves S alone");
        if (!(out == spec.m_guarantees[0])) {
            ++n_moved;
            // formula_implies counts the constants as atoms, so a rewrite to
            // `true` is weaker without the rule proving it.
            if (out.m_s.has_value() &&
                out.m_s->atom_name() != std::optional<std::string>("true")) {
                expect(psp::requirement_implies(spec.m_guarantees[0], out),
                       "mutate_requirement: a monotone S rewrite weakens: " +
                           out.to_string());
            }
        }
    }
    expect(n_moved > 0, "mutate_requirement: the S arm moves S");
}

// The crossover crosses one slot pair per side, drawing the donor apart from
// the target, and takes the pattern and the scope each from one parent.
TEST(psp_crossover_crosses_one_pair_per_side) {
    const Specification first = arbiter();
    const Specification second = with_guarantee(
        first, 0,
        Requirement(psp::pattern::BoundedResponse{4}, PspScopeKind::Globally,
                    Formula("req"), Formula("grant")));
    bool cross_slot = false;
    bool mixed = false;
    for (std::size_t seed = 0; seed < 64; ++seed) {
        const RandomSource source = make_random_source_from_seed(seed);
        const Specification child =
            psp::crossover_specifications(first, second, source);
        expect(child.m_guarantees.size() == first.m_guarantees.size() &&
                   child.m_assumptions.size() == first.m_assumptions.size(),
               "crossover: the first parent's shape is kept");
        std::size_t n_changed = 0;
        for (std::size_t slot = 0; slot < first.m_guarantees.size(); ++slot) {
            n_changed +=
                child.m_guarantees[slot] == first.m_guarantees[slot] ? 0U : 1U;
        }
        expect(n_changed <= 1, "crossover: one guarantee changes at most");
        const Requirement& late = child.m_guarantees[1];
        const bool late_count =
            std::holds_alternative<psp::pattern::BoundedResponse>(
                late.m_pattern) &&
            std::get<psp::pattern::BoundedResponse>(late.m_pattern).m_count ==
                4;
        cross_slot = cross_slot || late_count;
        for (const Requirement& req : child.m_guarantees) {
            const bool donor_count =
                std::holds_alternative<psp::pattern::BoundedResponse>(
                    req.m_pattern) &&
                std::get<psp::pattern::BoundedResponse>(req.m_pattern)
                        .m_count == 4;
            mixed = mixed ||
                    (donor_count && req.m_scope == PspScopeKind::AfterUntil);
        }
    }
    expect(cross_slot, "crossover: a donor can land in another slot");
    expect(mixed,
           "crossover: the pattern and the scope can come from different "
           "parents");
}

// A conditional added assumption is the response pattern, G(c -> F r), or the
// universality pattern over `c -> r`, G(c -> r), both under globally.
TEST(psp_add_assumption_draws_response_or_universality) {
    Config cfg = psp_arms_off();
    cfg.mutation.p_add_assumption = 1.0;
    cfg.mutation.p_conditional_assumption = 1.0;
    const Specification spec = arbiter();
    bool saw_response = false;
    bool saw_universality = false;
    for (std::size_t seed = 0; seed < 100; ++seed) {
        const Specification out = psp::mutate_specification(
            spec, make_random_source_from_seed(seed), cfg);
        expect(out.m_assumptions.size() == spec.m_assumptions.size() + 1,
               "psp add-assumption: one assumption is appended");
        const Requirement& added = out.m_assumptions.back();
        expect(added.m_scope == PspScopeKind::Globally,
               "psp add-assumption: the scope is globally");
        if (std::holds_alternative<psp::pattern::Response>(added.m_pattern)) {
            saw_response = true;
            expect(added.m_p.has_value() && added.m_s.has_value(),
                   "psp add-assumption: a response reads P and S");
        } else if (std::holds_alternative<psp::pattern::Universality>(
                       added.m_pattern)) {
            saw_universality = true;
            expect(!added.m_p.has_value() && added.m_s.has_value() &&
                       added.m_s->to_string().find("->") != std::string::npos,
                   "psp add-assumption: a universality reads S = c -> r");
        } else {
            expect(false, "psp add-assumption: an unexpected pattern");
        }
    }
    expect(saw_response && saw_universality,
           "psp add-assumption: both forms are reachable");
}

TEST(psp_empty_scope_is_detected) {
    expect(psp::empties_scope(bounded_response(1, "grant", "start", "start")),
           "empties_scope: after-until with Q implying R never opens");
    expect(psp::empties_scope(
               bounded_response(1, "grant", "start & !start", "stop")),
           "empties_scope: an unsatisfiable Q never opens");
    expect(psp::empties_scope(bounded_response(1, "grant", "false", "stop")),
           "empties_scope: Q rewritten to false never opens");
    expect(!psp::empties_scope(bounded_response(1, "grant")),
           "empties_scope: the arbiter's scope opens");
}

TEST(psp_gutted_repair_is_flagged_not_refused) {
    const TempDir dir("psp_gutting");
    const Specification original = arbiter();
    const Specification gutted = with_guarantee(
        original, 1, bounded_response(1, "!grant", "start & stop", "stop"));
    expect(
        psp::gutted_guarantees(original, gutted) == std::vector<std::size_t>{1},
        "gutted_guarantees: names the slot whose scope was emptied");
    expect(psp::gutted_guarantees(original, original).empty(),
           "gutted_guarantees: the original guts nothing");

    Scored<Specification> scored;
    scored.specification = gutted;
    const AggregateWeightedFitnessFunctionT<Specification> no_objectives(
        std::vector<WeightedFitnessFunctionT<Specification>>{});
    const std::size_t n_gutted = psp::write_repairs(
        {scored}, original, no_objectives, dir.path().string());
    expect(n_gutted == 1, "write_repairs: counts the gutted repair");
    expect(std::filesystem::exists(dir.path() / "repair_0.psp"),
           "write_repairs: a gutted repair is still written");
    const nlohmann::json fitness =
        nlohmann::json::parse(read_text(dir.path() / "repair_0.fitness.json"));
    expect(fitness.at("gutted") == nlohmann::json::array({1}),
           "write_repairs: the fitness record flags the gutted slot");
}

// The breeding operators over a few generations, twice from one seed: the
// same seed must give the same offspring.
std::vector<Specification> short_run(std::size_t seed) {
    Config cfg;
    cfg.mutation.p_add_assumption = 0.2;
    cfg.mutation.p_remove_guarantee = 0.2;
    cfg.mutation.p_monotone = 0.5;
    const RandomSource source = make_random_source_from_seed(seed);
    std::vector<Specification> pop{arbiter()};
    for (std::size_t generation = 0; generation < 6; ++generation) {
        std::vector<Specification> next;
        for (std::size_t i = 0; i < pop.size(); ++i) {
            const Specification& partner = pop[source.next_index(pop.size())];
            Specification child =
                psp::crossover_specifications(pop[i], partner, source);
            next.push_back(psp::mutate_specification(child, source, cfg));
            next.push_back(pop[i]);
        }
        pop = std::move(next);
    }
    return pop;
}

TEST(psp_short_run_is_deterministic) {
    const std::vector<Specification> first = short_run(11);
    const std::vector<Specification> second = short_run(11);
    expect(first == second, "psp operators: one seed breeds the same twice");
    expect(std::any_of(
               first.begin(), first.end(),
               [](const Specification& spec) { return !(spec == arbiter()); }),
           "psp operators: a short run moves something");
}

}  // namespace
