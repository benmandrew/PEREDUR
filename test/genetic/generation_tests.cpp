#include <algorithm>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "config.hpp"
#include "fitness/status.hpp"
#include "fixtures.hpp"
#include "genetic/demotion.hpp"
#include "genetic/generation.hpp"
#include "genetic/simplify.hpp"
#include "prop_formula.hpp"
#include "requirement.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "generation";

std::string first_condition(const Specification& spec) {
    return spec.m_guarantees.begin()->m_condition.to_string();
}

// --- simplification ---

// The stop is simplified with the condition and response. `until false` is
// Always spelt another way and folds into it, so the two do not split a cache
// key; `before false` keeps its kind, being valid rather than a respelling.
TEST(test_simplify_folds_until_false_into_always) {
    const auto simplified_timing = [](const Timing& timing) {
        return simplify_offspring(
                   Specification({}, {make_req("a", "b", timing)}, {}, {}))
            .m_guarantees.front()
            .m_timing;
    };
    expect(std::holds_alternative<timing::Always>(
               simplified_timing(timing::until(Formula("false & a")))),
           "simplify: until false should fold into always");
    expect(simplified_timing(timing::until(Formula("a | false"))) ==
               timing::until(Formula("a")),
           "simplify: an until stop should be simplified in place");
    expect(simplified_timing(timing::before(Formula("false & a"))) ==
               timing::before(Formula("false")),
           "simplify: before false should keep its kind");
}

// --- score_population ---

TEST(test_score_population_single_function) {
    const std::vector<Specification> pop = {make_spec("p", "q"),
                                            make_spec("r", "s")};
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.5; }, 1.0, ""}});
    const auto scored = score_population(RuntimeConfig{}, pop, fns);
    expect(scored.size() == 2,
           "score_population: should score every specification");
    expect(scored[0].fitness == 0.5,
           "score_population: single-function score should match return value");
    expect(scored[1].fitness == 0.5,
           "score_population: all equal fitness with constant function");
}

TEST(test_score_population_weighted_aggregation) {
    const std::vector<Specification> pop = {make_spec("p", "q")};
    // (0.0 * 1.0 + 1.0 * 3.0) / (1.0 + 3.0) == 0.75
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.0; }, 1.0, ""},
             {[](const Specification&) { return 1.0; }, 3.0, ""}});
    const auto scored = score_population(RuntimeConfig{}, pop, fns);
    expect(scored.size() == 1,
           "score_population: should produce one entry for a single-element "
           "population");
    expect(scored[0].fitness == 0.75,
           "score_population: should compute weighted average correctly");
}

TEST(test_score_population_equal_weights_give_average) {
    const std::vector<Specification> pop = {make_spec("p", "q")};
    // (0.2 * 1.0 + 0.8 * 1.0) / 2.0 == 0.5
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.2; }, 1.0, ""},
             {[](const Specification&) { return 0.8; }, 1.0, ""}});
    const auto scored = score_population(RuntimeConfig{}, pop, fns);
    expect(scored[0].fitness == 0.5,
           "score_population: equal weights should give arithmetic average");
}

TEST(test_score_population_drops_failing_individual) {
    const std::vector<Specification> pop = {
        make_spec("p", "q"), make_spec("boom", "q"), make_spec("r", "s")};
    // Mimics an external tool failing on one evolved formula: the individual
    // is dropped, the rest of the generation is scored as normal.
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction({{[](const Specification& spec) {
                                               if (first_condition(spec) ==
                                                   "boom") {
                                                   throw std::runtime_error(
                                                       "tool exited with code "
                                                       "2");
                                               }
                                               return 0.5;
                                           },
                                           1.0, ""}});
    const auto scored = score_population(RuntimeConfig{}, pop, fns);
    expect(scored.size() == 2,
           "score_population: should drop the individual that threw");
    expect(first_condition(scored[0].specification) == "p" &&
               first_condition(scored[1].specification) == "r",
           "score_population: survivors should keep their relative order");
}

TEST(test_score_population_circuit_breaker_trips) {
    const std::vector<Specification> pop = {
        make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")};
    // Every individual fails, as it would with a missing or broken tool. That
    // must abort rather than quietly evolving an empty population.
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction({{[](const Specification&) -> double {
                                               throw std::runtime_error(
                                                   "tool not found");
                                           },
                                           1.0, ""}});
    expect_throws<std::runtime_error>(
        [&] { score_population(RuntimeConfig{}, pop, fns); },
        "score_population: should abort when the whole generation fails");
}

// --- make_predicate_filter / filter_population ---

TEST(test_make_predicate_filter_keeps_matching) {
    const std::vector<Specification> pop = {make_spec("p", "q"),
                                            make_spec("r", "s")};
    const FilterFunction filter = make_predicate_filter(
        "",
        [](const Specification& spec) { return first_condition(spec) == "p"; });
    const auto survivors = filter(pop);
    expect(survivors.size() == 1,
           "make_predicate_filter: should remove non-matching specifications");
    expect(first_condition(survivors[0]) == "p",
           "make_predicate_filter: should keep the matching specification");
}

// A check that raises on one candidate rejects that candidate, the safe
// reading for a correctness check, and the rest of the population is judged
// as usual. Before the budget, the raise ended the run.
TEST(test_make_predicate_filter_rejects_a_candidate_whose_check_raises) {
    const std::vector<Specification> pop = {
        make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u"),
        make_spec("v", "w")};
    const std::size_t before = FilterErrorStats::n_rejected;
    for (const std::size_t in_flight : {std::size_t{1}, std::size_t{4}}) {
        const FilterFunction filter = make_predicate_filter(
            "raising",
            [](const Specification& spec) {
                if (first_condition(spec) == "r") {
                    throw std::runtime_error("unexpected output from black");
                }
                return true;
            },
            in_flight, FilterKind::Correctness, 0.15);
        const auto survivors = filter(pop);
        expect(survivors.size() == 3,
               "make_predicate_filter: a raising check rejects its candidate "
               "alone");
        expect(std::none_of(survivors.begin(), survivors.end(),
                            [](const Specification& spec) {
                                return first_condition(spec) == "r";
                            }),
               "make_predicate_filter: the candidate whose check raised is "
               "the one rejected");
    }
    expect(FilterErrorStats::n_rejected == before + 2,
           "make_predicate_filter: each rejection is tallied");
    expect(FilterErrorStats::reasons.count(
               "raising: unexpected output from black") == 1,
           "make_predicate_filter: the tally names the filter and the error");
}

// Above the budget the tooling is broken rather than the formulae, and the
// filter throws rather than reject the whole population, so a missing tool
// still ends the run in its first generation.
TEST(test_make_predicate_filter_throws_above_its_failure_budget) {
    const std::vector<Specification> pop = {
        make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u"),
        make_spec("v", "w")};
    const FilterFunction filter = make_predicate_filter(
        "broken",
        [](const Specification& /*spec*/) -> bool {
            throw std::runtime_error("black: cannot load libblack.so");
        },
        1, FilterKind::Correctness, 0.15);
    bool raised = false;
    try {
        (void)filter(pop);
    } catch (const std::runtime_error& error) {
        raised = std::string(error.what())
                     .find(
                         "the broken filter's check "
                         "failed for 4 of 4") != std::string::npos;
    }
    expect(raised,
           "make_predicate_filter: a check failing on every candidate should "
           "end the run, naming the filter");
}

TEST(test_tolerated_failures_matches_the_scoring_rule) {
    expect(tolerated_failures(0.15, 0) == 0,
           "tolerated_failures: nothing to tolerate in an empty stage");
    expect(tolerated_failures(0.15, 1) == 0,
           "tolerated_failures: never the whole of a stage");
    expect(tolerated_failures(0.15, 4) == 1,
           "tolerated_failures: always one, where the fraction rounds to 0");
    expect(tolerated_failures(0.15, 100) == 15,
           "tolerated_failures: the fraction of a large stage");
}

TEST(test_filter_population_empty_filter_list_keeps_all) {
    const std::vector<Specification> pop = {make_spec("p", "q"),
                                            make_spec("r", "s")};
    const auto survivors = filter_population(pop, {});
    expect(
        survivors.size() == 2,
        "filter_population: empty filter list should keep all specifications");
}

TEST(test_filter_population_removes_failing) {
    const std::vector<Specification> pop = {make_spec("p", "q"),
                                            make_spec("r", "s")};
    const std::vector<FilterFunction> filters = {
        make_predicate_filter("", [](const Specification& spec) {
            return first_condition(spec) == "p";
        })};
    const auto survivors = filter_population(pop, filters);
    expect(survivors.size() == 1,
           "filter_population: should remove specifications failing the "
           "predicate");
    expect(first_condition(survivors[0]) == "p",
           "filter_population: should keep the passing specification");
}

TEST(test_filter_population_applies_sequentially) {
    const std::vector<Specification> pop = {
        make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")};
    // First filter removes t; second filter removes r — only p survives.
    const std::vector<FilterFunction> filters = {
        make_predicate_filter("",
                              [](const Specification& spec) {
                                  return first_condition(spec) != "t";
                              }),
        make_predicate_filter("", [](const Specification& spec) {
            return first_condition(spec) != "r";
        })};
    const auto survivors = filter_population(pop, filters);
    expect(survivors.size() == 1,
           "filter_population: filters should be applied sequentially");
    expect(first_condition(survivors[0]) == "p",
           "filter_population: sequential filters should leave only p");
}

TEST(test_filter_population_population_level_maximal_elements) {
    // Keep only specs with the simplest (fewest-node) condition formula.
    const std::vector<Specification> pop = {make_spec("p", "q"),
                                            make_spec("p & r", "q")};
    const FilterFunction simplest_condition =
        [](const std::vector<Specification>& candidates) {
            if (candidates.empty()) {
                return candidates;
            }
            const std::size_t min_nodes =
                std::min_element(
                    candidates.begin(), candidates.end(),
                    [](const Specification& lhs, const Specification& rhs) {
                        return lhs.m_guarantees.begin()
                                   ->m_condition.n_subformulae() <
                               rhs.m_guarantees.begin()
                                   ->m_condition.n_subformulae();
                    })
                    ->m_guarantees.begin()
                    ->m_condition.n_subformulae();
            std::vector<Specification> result;
            for (const Specification& spec : candidates) {
                if (spec.m_guarantees.begin()->m_condition.n_subformulae() ==
                    min_nodes) {
                    result.push_back(spec);
                }
            }
            return result;
        };
    const auto survivors = filter_population(pop, {simplest_condition});
    expect(survivors.size() == 1,
           "filter_population: population-level filter should keep only "
           "maximal (simplest) elements");
    expect(first_condition(survivors[0]) == "p",
           "filter_population: should retain the specification with the "
           "simpler condition");
}

// --- evolve_generation ---

TEST(test_evolve_generation_produces_target_size) {
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.5; }, 1.0, ""}});

    const std::vector<ScoredSpecification> pop = score_population(
        RuntimeConfig{},
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    const auto next_gen =
        evolve_generation(Config{}, pop, 2, 0, fns, {}, make_source({}, 0));
    expect(
        next_gen.size() == 2,
        "evolve_generation: should produce the requested number of offspring");
}

TEST(test_evolve_generation_pads_up_to_target_size) {
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.5; }, 1.0, ""}});
    const std::vector<ScoredSpecification> pop = score_population(
        RuntimeConfig{}, {make_spec("p", "q"), make_spec("r", "s")}, fns);
    const auto next_gen =
        evolve_generation(Config{}, pop, 5, 0, fns, {}, make_source({}, 0));
    expect(next_gen.size() == 5,
           "evolve_generation: should pad the next generation back to the "
           "requested target size");
}

TEST(test_evolve_generation_selects_parents_before_offspring_filtering) {
    // The filter is applied after breeding, and the generation is then padded
    // back to the requested size if filtering shrinks the offspring pool.
    // Padding is truncation selection's path, so this pins WeightedAverage
    // rather than taking the Nsga2Apportion default: NSGA-II pools parents with
    // offspring to refill a generation, so it never reaches the duplication
    // below.
    Config cfg;
    cfg.genetic.selection_scheme = SelectionScheme::WeightedAverage;
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction(
            {{[](const Specification&) { return 0.5; }, 1.0, ""}});
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime, {make_spec("p", "q"), make_spec("r", "s")}, fns);
    const std::vector<FilterFunction> filters = {
        [](const std::vector<Specification>& candidates) {
            if (candidates.empty()) {
                return candidates;
            }
            return std::vector<Specification>{candidates.front()};
        }};
    const auto next_gen =
        evolve_generation(cfg, pop, 2, 0, fns, filters, make_source({}, 0));
    expect(next_gen.size() == 2,
           "evolve_generation: the generation should be padded back to the "
           "requested target size after filtering");
    expect(first_condition(next_gen[0].specification) ==
               first_condition(next_gen[1].specification),
           "evolve_generation: padded offspring should duplicate the "
           "surviving specification");
}

TEST(test_evolve_generation_elitism_preserves_best_through_filter) {
    // Fitness ranks "p" > "r" > "t", so ("p","q") is the top (elite) parent.
    const AggregateWeightedFitnessFunction fns =
        AggregateWeightedFitnessFunction({{[](const Specification& spec) {
                                               const std::string cond =
                                                   first_condition(spec);
                                               if (cond == "p") {
                                                   return 1.0;
                                               }
                                               if (cond == "r") {
                                                   return 0.5;
                                               }
                                               return 0.1;
                                           },
                                           1.0, ""}});
    // elitism_rate only drives truncation selection, so this pins
    // WeightedAverage rather than taking the Nsga2Apportion default: NSGA-II's
    // (mu+lambda) survivor pooling is already elitist, and keeps the top spec
    // alive at elitism_rate = 0 -- which is exactly why that is its natural
    // setting.
    Config cfg;
    cfg.genetic.selection_scheme = SelectionScheme::WeightedAverage;
    cfg.genetic.crossover_rate = 0.0;
    cfg.genetic.mutation_rate = 0.0;
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime,
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    // Drop every offspring whose condition is "p": the elite's own offspring is
    // removed, so only elitism can keep a "p" specification alive.
    const std::vector<FilterFunction> filters = {
        make_predicate_filter("", [](const Specification& spec) {
            return first_condition(spec) != "p";
        })};

    const auto with_elitism =
        evolve_generation(cfg, pop, 3, 1, fns, filters, make_source({}, 0));
    const bool elite_survived =
        std::any_of(with_elitism.begin(), with_elitism.end(),
                    [](const ScoredSpecification& scored) {
                        return first_condition(scored.specification) == "p";
                    });
    expect(elite_survived,
           "evolve_generation: the top spec survives verbatim as an elite even "
           "when a filter removes its offspring");

    // With no elitism the same filter leaves no "p" specification behind.
    const auto without_elitism =
        evolve_generation(cfg, pop, 3, 0, fns, filters, make_source({}, 0));
    const bool elite_absent =
        std::none_of(without_elitism.begin(), without_elitism.end(),
                     [](const ScoredSpecification& scored) {
                         return first_condition(scored.specification) == "p";
                     });
    expect(elite_absent,
           "evolve_generation: without elitism the filtered-out top spec does "
           "not survive");
}

// --- evolve_generation under the NSGA-II scheme ---

// Two objectives over the specs "p"/"r"/"t": objective A ranks p > r > t and
// objective B ranks t > r > p, so "p" Pareto-dominates both "r" and "t" while
// "r" and "t" trade off (mutually non-dominating).
AggregateWeightedFitnessFunction two_objective_fns() {
    return AggregateWeightedFitnessFunction({{[](const Specification& spec) {
                                                  const std::string cond =
                                                      first_condition(spec);
                                                  if (cond == "p") {
                                                      return 1.0;
                                                  }
                                                  if (cond == "r") {
                                                      return 0.6;
                                                  }
                                                  return 0.2;
                                              },
                                              1.0, "a"},
                                             {[](const Specification& spec) {
                                                  const std::string cond =
                                                      first_condition(spec);
                                                  if (cond == "p") {
                                                      return 1.0;
                                                  }
                                                  if (cond == "r") {
                                                      return 0.4;
                                                  }
                                                  return 0.8;
                                              },
                                              1.0, "b"}});
}

Config nsga2_apportion_config() {
    Config cfg;
    cfg.genetic.selection_scheme = SelectionScheme::Nsga2Apportion;
    return cfg;
}

TEST(test_evolve_generation_nsga2_apportion_trims_to_target_size) {
    const Config cfg = nsga2_apportion_config();
    const AggregateWeightedFitnessFunction fns = two_objective_fns();
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime,
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    const auto next_gen =
        evolve_generation(cfg, pop, 2, 0, fns, {}, make_source({}, 0));
    expect(next_gen.size() == 2,
           "evolve_generation/nsga2-apportion: (mu+lambda) pooling still "
           "yields exactly target_size survivors");
}

TEST(test_evolve_generation_nsga2_apportion_preserves_front_no_elitism) {
    Config cfg = nsga2_apportion_config();
    cfg.genetic.crossover_rate = 0.0;
    cfg.genetic.mutation_rate = 0.0;
    const AggregateWeightedFitnessFunction fns = two_objective_fns();
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime,
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    // Remove every "p" offspring: only NSGA-II's (mu+lambda) pooling, which
    // retains the original parent, can keep the Pareto-optimal "p" alive with
    // elitism_size = 0.
    const std::vector<FilterFunction> filters = {
        make_predicate_filter("", [](const Specification& spec) {
            return first_condition(spec) != "p";
        })};
    const auto next_gen =
        evolve_generation(cfg, pop, 3, 0, fns, filters, make_source({}, 0));
    const bool p_survived =
        std::any_of(next_gen.begin(), next_gen.end(),
                    [](const ScoredSpecification& scored) {
                        return first_condition(scored.specification) == "p";
                    });
    expect(p_survived,
           "evolve_generation/nsga2-apportion: the Pareto-optimal parent "
           "survives via (mu+lambda) pooling even with no elitism and its "
           "offspring filtered out");
}

// --- dedup_by_specification / replicate_to_size ---

// int stands in for Spec: both helpers need only hashing, equality, and
// copying, so the real Specification would add nothing but construction cost.
Scored<int> make_scored(int specification, std::size_t rank) {
    Scored<int> scored;
    scored.specification = specification;
    scored.rank = rank;
    return scored;
}

std::vector<int> specifications_of(const std::vector<Scored<int>>& population) {
    std::vector<int> out;
    out.reserve(population.size());
    for (const Scored<int>& scored : population) {
        out.push_back(scored.specification);
    }
    return out;
}

/// Copies of each of @p distinct present in @p replicated, in the order of
/// @p distinct.
std::vector<std::size_t> copy_counts(const std::vector<Scored<int>>& replicated,
                                     const std::vector<Scored<int>>& distinct) {
    std::vector<std::size_t> counts(distinct.size(), 0);
    for (std::size_t i = 0; i < distinct.size(); ++i) {
        counts[i] = static_cast<std::size_t>(std::count_if(
            replicated.begin(), replicated.end(),
            [&distinct, i](const Scored<int>& scored) {
                return scored.specification == distinct[i].specification;
            }));
    }
    return counts;
}

TEST(test_dedup_by_specification_keeps_first_occurrence_in_order) {
    const std::vector<Scored<int>> pool = {
        make_scored(7, 0), make_scored(3, 1), make_scored(7, 2),
        make_scored(9, 1), make_scored(3, 0), make_scored(7, 3)};
    const auto distinct = generation_detail::dedup_by_specification<int>(pool);
    expect(specifications_of(distinct) == std::vector<int>({7, 3, 9}),
           "dedup_by_specification: should keep the first occurrence of each "
           "specification, in first-occurrence order");
    expect(
        distinct[0].rank == 0 && distinct[1].rank == 1 && distinct[2].rank == 1,
        "dedup_by_specification: survivors should carry the metadata of the "
        "first occurrence, not a later duplicate");
}

TEST(test_dedup_by_specification_all_distinct_is_identity) {
    const std::vector<Scored<int>> pool = {make_scored(1, 0), make_scored(2, 1),
                                           make_scored(3, 2)};
    expect(specifications_of(generation_detail::dedup_by_specification<int>(
               pool)) == std::vector<int>({1, 2, 3}),
           "dedup_by_specification: a pool with no repeats should pass through "
           "unchanged");
}

TEST(test_replicate_to_size_produces_target_size) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 1), make_scored(3, 2)};
    expect(generation_detail::replicate_to_size(distinct, 10).size() == 10,
           "replicate_to_size: output should be exactly target_size");
}

TEST(test_replicate_to_size_keeps_every_individual) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 1), make_scored(3, 5),
        make_scored(4, 9)};
    const auto counts = copy_counts(
        generation_detail::replicate_to_size(distinct, 12), distinct);
    expect(std::all_of(counts.begin(), counts.end(),
                       [](std::size_t n) { return n >= 1; }),
           "replicate_to_size: every distinct individual should keep at least "
           "one copy, however poor its rank");
}

TEST(test_replicate_to_size_copies_non_increasing_in_rank) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 1), make_scored(3, 2)};
    const auto counts = copy_counts(
        generation_detail::replicate_to_size(distinct, 10), distinct);
    expect(counts[0] >= counts[1] && counts[1] >= counts[2],
           "replicate_to_size: a better rank should never get fewer copies "
           "than a worse one");
    // Weights 1, 1/2 and 1/3 over the 7 spare slots give quotas of 3.818,
    // 1.909 and 1.273; the floors allocate 5 and the two largest remainders
    // (1 then 0) take the rest. Ignoring rank would instead give {4, 3, 3},
    // so the exact split is what pins the 1 / (1 + rank) weighting down.
    expect(counts == std::vector<std::size_t>({5, 3, 2}),
           "replicate_to_size: copies should follow the 1 / (1 + rank) "
           "apportionment exactly");
}

TEST(test_replicate_to_size_is_deterministic) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 0), make_scored(3, 1),
        make_scored(4, 4)};
    const auto first = generation_detail::replicate_to_size(distinct, 17);
    const auto second = generation_detail::replicate_to_size(distinct, 17);
    expect(specifications_of(first) == specifications_of(second),
           "replicate_to_size: it draws no random numbers, so repeated calls "
           "on identical input must agree");
}

TEST(test_replicate_to_size_exact_fit_copies_once_each) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 1), make_scored(3, 2)};
    const auto replicated = generation_detail::replicate_to_size(distinct, 3);
    expect(specifications_of(replicated) == std::vector<int>({1, 2, 3}),
           "replicate_to_size: with no spare slots every individual should get "
           "exactly one copy, in input order");
}

TEST(test_replicate_to_size_single_individual_fills_population) {
    const std::vector<Scored<int>> distinct = {make_scored(42, 0)};
    const auto replicated = generation_detail::replicate_to_size(distinct, 5);
    expect(replicated.size() == 5 && specifications_of(replicated) ==
                                         std::vector<int>({42, 42, 42, 42, 42}),
           "replicate_to_size: a lone survivor should fill the whole "
           "population");
}

TEST(test_replicate_to_size_equal_ranks_apportion_evenly) {
    const std::vector<Scored<int>> distinct = {
        make_scored(1, 0), make_scored(2, 0), make_scored(3, 0),
        make_scored(4, 0)};
    const auto even = copy_counts(
        generation_detail::replicate_to_size(distinct, 12), distinct);
    expect(even == std::vector<std::size_t>({3, 3, 3, 3}),
           "replicate_to_size: equal ranks dividing exactly should split the "
           "population evenly");

    // 10 slots over 4 equal ranks cannot divide, so the remainder decides:
    // counts may differ by one, never more.
    const auto ragged = copy_counts(
        generation_detail::replicate_to_size(distinct, 10), distinct);
    const auto bounds = std::minmax_element(ragged.begin(), ragged.end());
    expect(*bounds.second - *bounds.first <= 1,
           "replicate_to_size: with equal ranks the largest-remainder split "
           "should differ by at most one copy");
}

std::size_t distinct_specifications(
    const std::vector<ScoredSpecification>& population) {
    std::set<std::size_t> hashes;
    for (const ScoredSpecification& scored : population) {
        hashes.insert(std::hash<Specification>{}(scored.specification));
    }
    return hashes.size();
}

TEST(test_evolve_generation_nsga2_apportion_produces_target_size) {
    const Config cfg = nsga2_apportion_config();
    const AggregateWeightedFitnessFunction fns = two_objective_fns();
    // Every parent is the same specification, so the pool deduplicates well
    // below target_size and the replication branch is the one under test.
    const std::vector<ScoredSpecification> pop =
        score_population(cfg.runtime,
                         {make_spec("p", "q"), make_spec("p", "q"),
                          make_spec("p", "q"), make_spec("p", "q")},
                         fns);
    const auto next =
        evolve_generation(cfg, pop, 4, 0, fns, {}, make_source({1, 2, 3}, 0));
    expect(next.size() == 4,
           "evolve_generation/nsga2-apportion: a pool that deduplicates below "
           "target_size must still be replicated back up to it");
}

TEST(test_evolve_generation_nsga2_apportion_retains_distinct_candidates) {
    const AggregateWeightedFitnessFunction fns = two_objective_fns();
    // "p" dominates both others on both objectives, so its three copies would
    // fill the rank-0 front of an undeduplicated pool, and cutting that pool at
    // target_size would keep the copies in preference to the distinct
    // candidates behind them. Deduplicating first leaves at least the three
    // distinct parents to fill the slots.
    const std::vector<Specification> specs = {
        make_spec("p", "q"), make_spec("p", "q"), make_spec("p", "q"),
        make_spec("r", "s"), make_spec("t", "u")};
    const Config apportioning = nsga2_apportion_config();
    const auto apportioned_next = evolve_generation(
        apportioning, score_population(apportioning.runtime, specs, fns), 4, 0,
        fns, {}, make_source({1, 2, 3}, 0));
    expect(distinct_specifications(apportioned_next) >= 3,
           "evolve_generation/nsga2-apportion: deduplicating before truncation "
           "should keep at least the three distinct parents when duplicates "
           "crowd the rank-0 front");
}

TEST(test_evolve_generation_nsga2_apportion_is_deterministic) {
    const Config cfg = nsga2_apportion_config();
    const AggregateWeightedFitnessFunction fns = two_objective_fns();
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime,
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    const auto first =
        evolve_generation(cfg, pop, 4, 0, fns, {}, make_source({1, 2, 3}, 0));
    const auto second =
        evolve_generation(cfg, pop, 4, 0, fns, {}, make_source({1, 2, 3}, 0));
    bool identical = first.size() == second.size();
    for (std::size_t i = 0; identical && i < first.size(); ++i) {
        identical = first_condition(first[i].specification) ==
                    first_condition(second[i].specification);
    }
    expect(identical,
           "evolve_generation/nsga2-apportion: apportionment draws no random "
           "numbers, so identical inputs and RNG produce an identical "
           "generation");
}

// --- maximality demotion ---

// A realizable `a -> x within 2` and the same guarantee loosened to within 3,
// each scored realizable and level on similarity, so plain NSGA-II puts both
// on front 0.
struct DemotionCase {
    Specification tight = Specification(
        {}, {make_req("a", "x", timing::within_ticks(2))}, {"a"}, {"x"});
    Specification loose = Specification(
        {}, {make_req("a", "x", timing::within_ticks(3))}, {"a"}, {"x"});
    AggregateWeightedFitnessFunction fns = AggregateWeightedFitnessFunction(
        {{[](const Specification&) { return k_status_realizable; }, 1.0,
          "status"},
         {[](const Specification&) { return 0.5; }, 1.0, "similarity"}});

    [[nodiscard]] std::vector<ScoredSpecification> next(
        const Config& cfg) const {
        return evolve_generation(
            cfg, score_population(cfg.runtime, {tight, loose}, fns), 2, 0, fns,
            {}, make_source({}, 0));
    }

    [[nodiscard]] static std::size_t rank_of(
        const std::vector<ScoredSpecification>& population,
        const Specification& spec) {
        for (const ScoredSpecification& scored : population) {
            if (scored.specification == spec) {
                return scored.rank;
            }
        }
        expect(false, "maximality demotion: the candidate should survive");
        return 0;
    }
};

Config demotion_config(bool demote, bool remove = false) {
    Config cfg = nsga2_apportion_config();
    cfg.genetic.crossover_rate = 0.0;
    cfg.genetic.mutation_rate = 0.0;
    cfg.genetic.maximality_demotion = demote;
    cfg.genetic.maximality_removal = remove;
    return cfg;
}

TEST(test_maximality_demotion_is_off_by_default) {
    expect(!Config{}.genetic.maximality_demotion,
           "maximality demotion: the key defaults to off");
    const DemotionCase demotion;
    const std::size_t before = DemotionStats::n_demoted;
    const std::vector<ScoredSpecification> next =
        demotion.next(demotion_config(Config{}.genetic.maximality_demotion));
    expect(DemotionCase::rank_of(next, demotion.loose) == 0,
           "maximality demotion: off, the looser candidate stays on front 0");
    expect(DemotionStats::n_demoted == before,
           "maximality demotion: off, nothing is counted");
}

TEST(test_maximality_demotion_moves_the_weaker_candidate_down) {
    const DemotionCase demotion;
    const std::size_t before = DemotionStats::n_demoted;
    const std::vector<ScoredSpecification> next =
        demotion.next(demotion_config(true));
    expect(DemotionCase::rank_of(next, demotion.tight) == 0 &&
               DemotionCase::rank_of(next, demotion.loose) == 1,
           "maximality demotion: on, the proved-weaker realizable candidate "
           "drops one front");
    expect(next.front().specification == demotion.tight,
           "maximality demotion: the stronger candidate leads the order");
    expect(DemotionStats::n_demoted == before + 1,
           "maximality demotion: one demotion at survivor selection is "
           "counted once");
}

TEST(test_maximality_removal_drops_the_weaker_candidate) {
    expect(!Config{}.genetic.maximality_removal,
           "maximality removal: the key defaults to off");
    const DemotionCase demotion;
    const std::size_t demoted_before = DemotionStats::n_demoted;
    const std::size_t removed_before = DemotionStats::n_removed;
    const std::vector<ScoredSpecification> next =
        demotion.next(demotion_config(true, true));
    // Two slots and one distinct survivor: replication fills both with the
    // stronger candidate, where demotion would have kept one slot for each.
    expect(next.size() == 2, "maximality removal: the population keeps size");
    for (const ScoredSpecification& scored : next) {
        expect(scored.specification == demotion.tight,
               "maximality removal: only the stronger candidate survives");
        expect(scored.rank == 0,
               "maximality removal: the stronger candidate stays on front 0");
    }
    expect(DemotionStats::n_removed == removed_before + 1,
           "maximality removal: one removal is counted once");
    expect(DemotionStats::n_demoted == demoted_before,
           "maximality removal: a removed candidate is not counted demoted");
}

// A cycle the rule proves in one direction only can flag every realizable
// candidate; no such pair is known among real requirements, so the flags are
// set by hand. Removal must then keep the whole pool and demote instead.
TEST(test_maximality_removal_falls_back_when_every_candidate_is_flagged) {
    const DemotionCase demotion;
    const Config cfg = demotion_config(true, true);
    std::vector<ScoredSpecification> pool = score_population(
        cfg.runtime, {demotion.tight, demotion.loose}, demotion.fns);
    std::vector<bool> flags = {true, true};
    const std::size_t removed = DemotionStats::n_removed;
    const std::size_t demoted = DemotionStats::n_demoted;
    const std::size_t fallbacks = DemotionStats::n_removal_fallbacks;
    generation_detail::remove_flagged(pool, flags);
    expect(pool.size() == 2 && pool[0].specification == demotion.tight &&
               pool[1].specification == demotion.loose,
           "maximality removal: a fully flagged pool keeps every candidate");
    expect(flags == std::vector<bool>{true, true},
           "maximality removal: the fallback leaves the flags to demote");
    expect(DemotionStats::n_removal_fallbacks == fallbacks + 1,
           "maximality removal: the fallback is counted once");
    expect(DemotionStats::n_removed == removed,
           "maximality removal: the fallback removes nothing");
    expect(DemotionStats::n_demoted == demoted + 2,
           "maximality removal: the fallback counts its demotions");

    // One flag of two: the flagged candidate goes and no fallback is counted.
    std::vector<bool> one = {false, true};
    generation_detail::remove_flagged(pool, one);
    expect(pool.size() == 1 && pool[0].specification == demotion.tight &&
               one.empty(),
           "maximality removal: a partly flagged pool loses the flagged one");
    expect(DemotionStats::n_removal_fallbacks == fallbacks + 1 &&
               DemotionStats::n_removed == removed + 1,
           "maximality removal: a partial removal is no fallback");
}

TEST(test_maximality_removal_off_keeps_demotion) {
    const DemotionCase demotion;
    const std::size_t removed_before = DemotionStats::n_removed;
    const std::vector<ScoredSpecification> off =
        demotion.next(demotion_config(true, false));
    const std::vector<ScoredSpecification> demote =
        demotion.next(demotion_config(true));
    expect(off.size() == demote.size(),
           "maximality removal: off, the population matches demotion");
    for (std::size_t i = 0; i < off.size(); ++i) {
        expect(off[i].specification == demote[i].specification &&
                   off[i].rank == demote[i].rank,
               "maximality removal: off, each slot matches demotion");
    }
    expect(DemotionCase::rank_of(off, demotion.loose) == 1,
           "maximality removal: off, the weaker candidate is demoted, not "
           "removed");
    expect(DemotionStats::n_removed == removed_before,
           "maximality removal: off, nothing is counted");
}

TEST(test_survivor_selection_is_counted_with_demotion_off) {
    const DemotionCase demotion;
    const std::size_t selections = SurvivorSelectionStats::n_selections;
    const std::size_t truncated = SurvivorSelectionStats::n_truncated;
    const std::size_t replicated = SurvivorSelectionStats::n_replicated;
    const std::size_t pool_sum = SurvivorSelectionStats::pool_size_sum;
    // Two parents and two identical offspring pool to two distinct
    // candidates, which fill the two slots exactly.
    (void)demotion.next(demotion_config(false));
    expect(SurvivorSelectionStats::n_selections == selections + 1,
           "survivor selection: one selection is counted");
    expect(SurvivorSelectionStats::pool_size_sum == pool_sum + 2,
           "survivor selection: the distinct pool of two is summed");
    expect(SurvivorSelectionStats::n_truncated == truncated &&
               SurvivorSelectionStats::n_replicated == replicated,
           "survivor selection: a pool of exactly target_size is neither "
           "truncated nor replicated");
    // Removal leaves one distinct candidate for two slots: replicated.
    (void)demotion.next(demotion_config(true, true));
    expect(SurvivorSelectionStats::n_replicated == replicated + 1,
           "survivor selection: a pool below target_size is replicated");
    expect(SurvivorSelectionStats::pool_size_sum == pool_sum + 3,
           "survivor selection: the pool is measured after removal");
}

// --- evolve_generation under the random scheme ---

TEST(test_shuffle_population_is_fisher_yates) {
    // Every draw answers 0: the last slot swaps with the first, then the
    // second with the first.
    std::vector<int> population = {1, 2, 3};
    generation_detail::shuffle_population(population, make_source({}, 0));
    expect(population == std::vector<int>{2, 3, 1},
           "shuffle_population: draws of 0 give the Fisher-Yates order");
}

// One objective ranking p > r > t, or t > r > p when @p reversed.
AggregateWeightedFitnessFunction ranked_fns(bool reversed) {
    return AggregateWeightedFitnessFunction(
        {{[reversed](const Specification& spec) {
              const std::string cond = first_condition(spec);
              double value = 0.0;
              if (cond == "p") {
                  value = 1.0;
              } else if (cond == "r") {
                  value = 0.5;
              }
              return reversed ? 1.0 - value : value;
          },
          1.0, "a"}});
}

std::vector<std::string> survivors_under(SelectionScheme scheme,
                                         bool reversed) {
    Config cfg;
    cfg.genetic.selection_scheme = scheme;
    cfg.genetic.crossover_rate = 0.0;
    cfg.genetic.mutation_rate = 0.0;
    const AggregateWeightedFitnessFunction fns = ranked_fns(reversed);
    const std::vector<ScoredSpecification> pop = score_population(
        cfg.runtime,
        {make_spec("p", "q"), make_spec("r", "s"), make_spec("t", "u")}, fns);
    const auto next_gen =
        evolve_generation(cfg, pop, 2, 0, fns, {}, make_source({1, 2}, 0));
    std::vector<std::string> names;
    names.reserve(next_gen.size());
    for (const ScoredSpecification& scored : next_gen) {
        names.push_back(first_condition(scored.specification));
    }
    std::sort(names.begin(), names.end());
    return names;
}

TEST(test_evolve_generation_random_reads_no_objective) {
    const std::vector<std::string> forward =
        survivors_under(SelectionScheme::Random, false);
    expect(forward.size() == 2,
           "evolve_generation/random: the survivors fill target_size");
    expect(forward == survivors_under(SelectionScheme::Random, true),
           "evolve_generation/random: reversing the objective leaves the "
           "survivors unchanged");
    expect(survivors_under(SelectionScheme::Nsga2Apportion, false) !=
               survivors_under(SelectionScheme::Nsga2Apportion, true),
           "evolve_generation/random: under nsga2-apportion the same reversal "
           "moves the survivors, so the check above has teeth");
}

}  // namespace
