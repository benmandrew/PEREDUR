#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/syntactic_similarity.hpp"
#include "genetic/generation.hpp"
#include "prop_formula.hpp"
#include "requirement.hpp"
#include "runner/spot.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "semantic_similarity";

TEST(test_semantic_similarity_identical_requirements_score_two) {
    const Requirement requirement{Formula("P"), Formula("Q"),
                                  timing::immediately()};
    const double score = semantic_similarity(requirement, requirement, 1);
    expect(std::fabs(score - 1.0) < 1e-12,
           "semantic-similarity: identical requirements should have score 1");
}

TEST(test_semantic_similarity_formula_value_explicit_step_count) {
    const Requirement requirement{Formula("P"), Formula("Q"),
                                  timing::immediately()};
    const Requirement other_requirement{Formula("P"), Formula("P|Q"),
                                        timing::immediately()};
    const double score = semantic_similarity(requirement, other_requirement, 1);
    // (P -> Q) traces are a strict subset of (P -> P|Q) traces, so the
    // conjunction count equals the (P -> Q) count exactly: 3 of the 4 one-step
    // traces against all 4. first == log 3 / log 3 == 1, second == log 3 /
    // log 4, and the harmonic mean is 2 log 3 / (log 3 + log 4).
    const double expected =
        2.0 * std::log(3.0) / (std::log(3.0) + std::log(4.0));
    expect(std::fabs(score - expected) < 1e-12,
           "semantic-similarity: expected score 2 log 3 / log 12 from formula");
}

TEST(test_semantic_similarity_default_overload_matches_explicit_step_count) {
    const Requirement requirement{Formula("P"), Formula("Q"),
                                  timing::immediately()};
    const Requirement other_requirement{Formula("P"), Formula("P|Q"),
                                        timing::immediately()};
    // The Config overload takes specifications, so each requirement is the one
    // guarantee of its own.
    const Config cfg;
    const Specification spec({}, {requirement}, {"P"}, {"Q"});
    const Specification other_spec({}, {other_requirement}, {"P"}, {"Q"});
    const double with_default =
        semantic_similarity(spec, other_spec, cfg.model_counting);
    const double with_explicit = semantic_pair_similarity(
        requirement, other_requirement, cfg.model_counting.default_bound);
    expect(std::fabs(with_default - with_explicit) < 1e-12,
           "semantic-similarity: Config overload should use the config's bound "
           "and metric");
}

TEST(test_semantic_similarity_identical_specifications_score_one) {
    const Specification spec(
        {},
        {Requirement{Formula("P"), Formula("Q"), timing::immediately()},
         Requirement{Formula("P"), Formula("!Q"), timing::immediately()}},
        {"P"}, {"Q"});
    const double score = semantic_similarity(spec, spec, 1);
    expect(std::fabs(score - 1.0) < 1e-12,
           "semantic-similarity: identical specifications should have score 1");
}

// Regression: the p_add_assumption mutation grows a candidate's assumption
// list, so a candidate can be scored against an original with fewer
// assumptions. The specification-level overload used to advance a second
// iterator in lockstep to the first spec's end, running it past the shorter
// spec's assumptions (an assertion in debug builds, undefined behaviour once
// NDEBUG disables it). The score must stay finite, bounded, and independent of
// argument order.
TEST(test_semantic_similarity_differing_assumption_counts) {
    const Requirement req_q{Formula("P"), Formula("Q"), timing::immediately()};
    const Requirement req_not_q{Formula("P"), Formula("!Q"),
                                timing::immediately()};
    const Specification original({req_q}, {req_q}, {"P"}, {"Q"});
    const Specification candidate({req_not_q, req_q}, {req_q}, {"P"}, {"Q"});
    const double candidate_vs_original =
        semantic_similarity(candidate, original, 1);
    const double original_vs_candidate =
        semantic_similarity(original, candidate, 1);
    expect(std::isfinite(candidate_vs_original) &&
               candidate_vs_original >= 0.0 && candidate_vs_original <= 1.0,
           "semantic-similarity: a candidate with an extra assumption must "
           "score a finite, bounded value against the original (no "
           "out-of-bounds read)");
    expect(std::fabs(candidate_vs_original - original_vs_candidate) < 1e-12,
           "semantic-similarity: differing assumption counts score the same in "
           "either argument order");
}

TEST(test_semantic_similarity_specification_averages_requirements) {
    const Requirement req_imm{Formula("P"), Formula("Q"),
                              timing::immediately()};
    const Requirement req_next{Formula("P"), Formula("Q"),
                               timing::next_timepoint()};
    const Requirement req_within{Formula("P"), Formula("Q"),
                                 timing::within_ticks(3)};
    const Requirement req_for{Formula("P"), Formula("Q"), timing::for_ticks(2)};
    const Requirement req_after{Formula("P"), Formula("Q"),
                                timing::after_ticks(2)};
    // Eq. 8 of the paper: req_within is identical in both specs and scores 1;
    // req_imm/req_next and req_for/req_after differ and score their pair
    // similarity. The score is the mean over all three slots.
    const Specification spec1({}, {req_imm, req_within, req_for}, {"P"}, {"Q"});
    const Specification spec2({}, {req_next, req_within, req_after}, {"P"},
                              {"Q"});
    const double score = semantic_similarity(spec1, spec2, 1);
    const double expected =
        (1.0 + semantic_pair_similarity(req_imm, req_next, 1) +
         semantic_pair_similarity(req_for, req_after, 1)) /
        3.0;
    expect(std::fabs(score - expected) < 1e-12,
           "semantic-similarity: specification score should average over "
           "every slot, an unchanged pair scoring 1");
}

// Two distinct eventually-timing requirements. Their conjunction produces a
// generalized-Buchi automaton; the old HOA parser over-counted accepting states
// and returned similarity > 1. Verifies the result stays in [0, 1].
TEST(test_semantic_similarity_liveness_in_range) {
    const Requirement req_a{Formula("P"), Formula("Q"), timing::eventually()};
    // A, B avoid SPOT's reserved LTL operator letters (e.g. R for Release).
    const Requirement req_b{Formula("A"), Formula("B"), timing::eventually()};
    const double identical = semantic_similarity(req_a, req_a, 4);
    expect(std::fabs(identical - 1.0) < 1e-12,
           "semantic-similarity: identical eventually reqs must score 1");
    const double cross = semantic_similarity(req_a, req_b, 4);
    expect(cross >= 0.0 && cross <= 1.0,
           "semantic-similarity: eventually cross-score must lie in [0, 1]");
}

// A bounded timing (WithinTicks/AfterTicks/...) compiles to a safety automaton
// -- ltl2tgba emits "acc-name: all", and a violating trace is rejected by
// running out of transitions. Eventually compiles to a Buchi automaton, which
// is complete: every trace has a run, and rejection is carried entirely by the
// accepting mask. Counting k-step traces asks the same question of both only
// once k reaches the bounded operand's horizon (ticks + 1). Below it the safety
// automaton has not yet reached its stuck transition, so it still counts traces
// that already missed the deadline -- more than the Buchi side admits for the
// weaker formula it implies. The containment ratio then exceeds 1.
TEST(test_semantic_similarity_bounded_timing_vs_eventually_in_range) {
    const Requirement within5{Formula("true"), Formula("lift_off"),
                              timing::within_ticks(5), ConditionType::Trigger};
    const Requirement eventually{Formula("true"), Formula("lift_off"),
                                 timing::eventually(), ConditionType::Trigger};
    // Spans both sides of the horizon (6): 3-5 are below it, 6-10 at or above.
    for (const std::size_t step_count : {3U, 4U, 5U, 6U, 7U, 10U}) {
        const double score =
            semantic_similarity(within5, eventually, step_count);
        expect(score >= 0.0 && score <= 1.0,
               "semantic-similarity: WithinTicks(5) vs Eventually must stay in "
               "[0, 1] at bound " +
                   std::to_string(step_count) +
                   ", including below the horizon where the safety automaton "
                   "has not yet enforced its deadline");
    }
}

// The same defect at the shipped default_bound of 10: mutate_timing can raise a
// requirement's tick count to 10 or beyond, putting its horizon (11) above the
// bound. Guards against treating the defect as a small-bound curiosity.
TEST(test_semantic_similarity_deep_ticks_at_default_bound_in_range) {
    const Requirement within10{Formula("true"), Formula("lift_off"),
                               timing::within_ticks(10),
                               ConditionType::Trigger};
    const Requirement eventually{Formula("true"), Formula("lift_off"),
                                 timing::eventually(), ConditionType::Trigger};
    const double score = semantic_similarity(
        within10, eventually, Config{}.model_counting.default_bound);
    expect(score >= 0.0 && score <= 1.0,
           "semantic-similarity: a WithinTicks(10) mutant scored against "
           "Eventually at the default bound must stay in [0, 1]");
}

// An atom-rich pair whose horizon (21) sits above the ceiling a 128-bit Count
// imposed: max_representable_step_count clamped to 127/10 == 12, so the bound
// landed below the horizon and reopened the ratio defect documented on
// effective_step_count. long double's 16384-bit exponent range lifts the clamp
// to 1638, letting the bound actually reach the horizon.
TEST(test_semantic_similarity_atom_rich_deep_horizon_in_range) {
    const Formula condition("a0 & a1 & a2 & a3 & a4");
    const Requirement wide{condition, Formula("a5 | a6 | a7 | a8 | a9"),
                           timing::within_ticks(20), ConditionType::Trigger};
    const Requirement narrow{condition, Formula("a5 | a6"),
                             timing::within_ticks(20), ConditionType::Trigger};
    const double self_score = semantic_similarity(wide, wide, 1);
    expect(std::fabs(self_score - 1.0) < 1e-12,
           "semantic-similarity: an atom-rich requirement scored against "
           "itself must be exactly 1 even once the horizon drives the bound "
           "past the old 128-bit clamp");
    const double cross_score = semantic_similarity(wide, narrow, 1);
    expect(cross_score >= 0.0 && cross_score <= 1.0,
           "semantic-similarity: a 10-atom pair with a horizon of 21 must stay "
           "in [0, 1] (got " +
               std::to_string(cross_score) + ")");
}

// A conjunction count is mathematically at most either individual count, but
// once Count is a float and the counts climb past the 64-bit mantissa, a
// rounding error larger than double's precision can leave it slightly greater
// -- driving a directional ratio above 1. Feeding that straight in checks the
// [0, 1] clamp in semantic_similarity_from_counts: without it the harmonic mean
// would exceed 1. The overshoot (2^30 against a 2^70 count) is deliberately
// coarser than double epsilon so it survives the cast to double before the
// logarithm, which a mere ulp of long double would not.
TEST(test_semantic_similarity_from_counts_clamps_rounding_overshoot) {
    const Count base = std::ldexp(Count{1}, 70);
    // base + 2^30 is exact and strictly greater in long double's 64-bit
    // mantissa (the two differ by 40 bits), so the conjunction count exceeds
    // the individual counts and the directional log ratios land just above 1.
    const Count overshoot = base + std::ldexp(Count{1}, 30);
    const SemanticSimilarityCounts counts{base, base, overshoot};
    const double score = semantic_similarity_from_counts(counts);
    expect(score >= 0.0 && score <= 1.0,
           "semantic-similarity: a conjunction count rounded above the "
           "individual counts must still yield a score in [0, 1] (got " +
               std::to_string(score) + ")");
    // Both ratios clamp to exactly 1, so the harmonic mean is exactly 1 -- the
    // clamp lands on the boundary, it does not merely bound from above.
    expect(std::fabs(score - 1.0) < 1e-12,
           "semantic-similarity: clamped ratios of 1 must give exactly 1");
}

// Checks that all timing variants produce similarity in [0, 1] when compared
// cross-requirement. This exercises both safety and liveness automaton paths.
TEST(test_semantic_similarity_all_timings_in_range) {
    const Requirement other{Formula("P"), Formula("A"), timing::immediately()};
    const std::vector<std::pair<std::string, Requirement>> cases = {
        {"immediately",
         Requirement(Formula("P"), Formula("Q"), timing::immediately())},
        {"next-timepoint",
         Requirement(Formula("P"), Formula("Q"), timing::next_timepoint())},
        {"within-ticks",
         Requirement(Formula("P"), Formula("Q"), timing::within_ticks(2))},
        {"for-ticks",
         Requirement(Formula("P"), Formula("Q"), timing::for_ticks(2))},
        {"after-ticks",
         Requirement(Formula("P"), Formula("Q"), timing::after_ticks(1))},
        {"eventually",
         Requirement(Formula("P"), Formula("Q"), timing::eventually())},
    };
    for (const auto& [label, req] : cases) {
        const double self_score = semantic_similarity(req, req, 2);
        expect(
            std::fabs(self_score - 1.0) < 1e-12,
            "semantic-similarity: " + label + " identical reqs must score 1");
        const double cross_score = semantic_similarity(req, other, 2);
        expect(
            cross_score >= 0.0 && cross_score <= 1.0,
            "semantic-similarity: " + label + " cross score must be in [0, 1]");
    }
}

// Propositionally-equivalent responses that differ syntactically must produce
// the same semantic similarity when scored against the same original.
// Regression: repair_2 and repair_13 from the takeoff-unfixed-1 run had
// divergent stored scores because the automata happened to differ in an older
// version of requirement_to_ltl; the current code must agree.
TEST(test_semantic_similarity_propequiv_responses_score_equal) {
    // repair_2.req2: response = !((!tr & lo) -> tr)  ≡  !tr & lo
    const Requirement repair2_req2{
        Formula("true"),
        Formula("!(((!(takeoff_roll)) & (lift_off)) -> (takeoff_roll))"),
        timing::within_ticks(5), ConditionType::Trigger};
    // repair_13.req2: response = !tr & lo  (same formula, simpler string)
    const Requirement repair13_req2{
        Formula("true"), Formula("(!(takeoff_roll)) & (lift_off)"),
        timing::within_ticks(5), ConditionType::Trigger};
    // original req2
    const Requirement original_req2{
        Formula("true"), Formula("!(takeoff_roll) & (lift_off)"),
        timing::within_ticks(7), ConditionType::Trigger};
    const double score2 = semantic_similarity(
        repair2_req2, original_req2, Config{}.model_counting.default_bound);
    const double score13 = semantic_similarity(
        repair13_req2, original_req2, Config{}.model_counting.default_bound);
    expect(std::fabs(score2 - score13) < 1e-12,
           "semantic-similarity: propositionally-equivalent responses must "
           "score identically against the same original (got " +
               std::to_string(score2) + " vs " + std::to_string(score13) + ")");
}

// With 2^10 shared traces out of 2^20 the count ratio would be 2^-10, while
// the metric returns log(2^10)/log(2^20) == 1/2 -- the ratio of growth rates,
// which is what keeps it stable as the counting bound (and hence the counts'
// magnitude) grows. Exercised through semantic_similarity_from_counts, without
// invoking the model counter.
TEST(test_semantic_similarity_compares_growth_rates) {
    const Count whole = std::ldexp(Count{1}, 20);
    const Count shared = std::ldexp(Count{1}, 10);
    const SemanticSimilarityCounts counts{whole, whole, shared};

    const double logarithmic = semantic_similarity_from_counts(counts);
    expect(std::fabs(logarithmic - 0.5) < 1e-12,
           "semantic-similarity: the logarithmic metric must return the "
           "growth-rate ratio 1/2 for a 2^10-of-2^20 overlap");

    const SemanticSimilarityCounts identical{whole, whole, whole};
    expect(std::fabs(semantic_similarity_from_counts(identical) - 1.0) < 1e-12,
           "semantic-similarity: the logarithmic metric must score identical "
           "counts exactly 1");
}

// The split scoring path dispatches one term per changed slot and folds them
// with the fixed sum of the other slots, so the two have to agree by
// construction rather than by inspection.
TEST(test_semantic_similarity_terms_mean_matches_the_score) {
    const Requirement req_imm{Formula("P"), Formula("Q"),
                              timing::immediately()};
    const Requirement req_next{Formula("P"), Formula("Q"),
                               timing::next_timepoint()};
    const Requirement req_within{Formula("P"), Formula("Q"),
                                 timing::within_ticks(3)};
    const Requirement req_for{Formula("P"), Formula("Q"), timing::for_ticks(2)};
    const Requirement req_after{Formula("P"), Formula("Q"),
                                timing::after_ticks(2)};
    const Specification spec1({}, {req_imm, req_within, req_for}, {"P"}, {"Q"});
    const Specification spec2({}, {req_next, req_within, req_after}, {"P"},
                              {"Q"});
    const SemanticTerms terms = semantic_similarity_terms(spec1, spec2, 1);
    expect(terms.m_counted.size() == 2 && terms.m_fixed_sum == 1.0 &&
               terms.m_n_slots == 3,
           "semantic-similarity: one counted term per changed slot, and the "
           "unchanged slot should add 1 to the fixed sum");
    double total = terms.m_fixed_sum;
    for (const std::function<double()>& term : terms.m_counted) {
        total += term();
    }
    const double mean = total / static_cast<double>(terms.m_n_slots);
    expect(std::fabs(mean - semantic_similarity(spec1, spec2, 1)) < 1e-12,
           "semantic-similarity: the mean of the terms must equal the score "
           "the same arguments return, or the split scoring path grades "
           "differently from the serial one");
}

TEST(test_semantic_similarity_terms_are_fixed_when_nothing_differs) {
    const Requirement req{Formula("P"), Formula("Q"), timing::immediately()};
    const Specification spec({}, {req}, {"P"}, {"Q"});
    const SemanticTerms terms = semantic_similarity_terms(spec, spec, 1);
    expect(terms.m_counted.empty() && terms.m_fixed_sum == 1.0 &&
               terms.m_n_slots == 1,
           "semantic-similarity: identical specifications should need no "
           "model count, each slot scoring 1 in the fixed sum");
}

// Eq. 8 of the paper: an added requirement is a slot of its own scoring 0, and
// an unchanged slot scores 1, so a candidate that only gains an assumption
// scores below 1.
TEST(test_semantic_similarity_counts_added_and_unchanged_slots) {
    const Requirement guarantee{Formula("P"), Formula("Q"),
                                timing::immediately()};
    const Requirement assumption{Formula("P"), Formula("P"), timing::always()};
    const Specification original({}, {guarantee}, {"P"}, {"Q"});
    const Specification grown({assumption}, {guarantee}, {"P"}, {"Q"});
    const SemanticTerms terms = semantic_similarity_terms(grown, original, 1);
    expect(terms.m_counted.empty() && terms.m_fixed_sum == 1.0 &&
               terms.m_n_slots == 2,
           "semantic-similarity: the added assumption is a slot with no "
           "counterpart, and the guarantee is unchanged");
    expect(std::fabs(semantic_similarity(grown, original, 1) - 0.5) < 1e-12,
           "semantic-similarity: one unchanged slot of two scores 1/2");
}

// --- keyword orders ---

constexpr std::size_t k_keyword_bound = 5;

// Slot 0 unchanged, slot 1 differs in timing and condition type, slot 2 in its
// response alone, so the score averages the unchanged slot's 1 with two changed
// pairs. Every slot within a
// side is distinct, because the constructor drops a repeated requirement.
struct KeywordFixture {
    Specification m_original;
    Specification m_moved;
    double m_trace_mean = 0.0;
    double m_keyword_mean = 0.0;
};

KeywordFixture keyword_fixture() {
    const Requirement same{Formula("P"), Formula("Q"), timing::immediately()};
    const Requirement timed(Formula("P"), Formula("Q"), timing::within_ticks(3),
                            ConditionType::Continual);
    const Requirement retimed(Formula("P"), Formula("Q"),
                              timing::within_ticks(4), ConditionType::Trigger);
    const Requirement narrow{Formula("P"), Formula("Q"), timing::always()};
    const Requirement wider{Formula("P"), Formula("P|Q"), timing::always()};
    KeywordFixture fixture{
        Specification({}, {same, timed, narrow}, {"P"}, {"Q"}),
        Specification({}, {same, retimed, wider}, {"P"}, {"Q"}),
        0.0,
        0.0,
    };
    fixture.m_trace_mean =
        (semantic_similarity(timed, retimed, k_keyword_bound) +
         semantic_similarity(narrow, wider, k_keyword_bound)) /
        2.0;
    fixture.m_keyword_mean = (keyword_order_similarity(timed, retimed) +
                              keyword_order_similarity(narrow, wider)) /
                             2.0;
    return fixture;
}

TEST(test_semantic_score_averages_trace_and_keyword_orders) {
    const KeywordFixture fixture = keyword_fixture();
    const double mixed = semantic_similarity(fixture.m_original,
                                             fixture.m_moved, k_keyword_bound);
    const double changed_pair =
        (fixture.m_trace_mean + fixture.m_keyword_mean) / 2.0;
    expect(std::fabs(mixed - ((1.0 + (2.0 * changed_pair)) / 3.0)) < 1e-12,
           "keyword-similarity: the score averages the trace count and the "
           "keyword orders over the changed pairs, beside the unchanged slot");
    const SemanticTerms terms = semantic_similarity_terms(
        fixture.m_original, fixture.m_moved, k_keyword_bound);
    double total = terms.m_fixed_sum;
    for (const std::function<double()>& term : terms.m_counted) {
        total += term();
    }
    expect(terms.m_counted.size() == 2 && terms.m_n_slots == 3 &&
               std::fabs((total / 3.0) - mixed) < 1e-12,
           "keyword-similarity: the split scoring path must mix the same way");
}

// The semantic objective model-counts changed_requirement_pairs' live rows, so
// the mean over all four slots, (trace + keyword) / 2 for those rows, 0 for the
// removed slot and 1 for the unchanged one, has to be the semantic score a run
// computes.
TEST(test_changed_requirement_pairs_rebuild_the_score) {
    const Scope in_mode{ScopeKind::In, "m"};
    const Requirement same{Formula("P"), Formula("Q"), timing::immediately()};
    const Requirement timed{Formula("P"), Formula("Q"),
                            timing::within_ticks(3)};
    const Requirement retimed{Formula("P"), Formula("Q"),
                              timing::within_ticks(5)};
    const Requirement global{Formula("P"), Formula("Q"), timing::always()};
    const Requirement scoped(Formula("P"), Formula("Q"), timing::always(),
                             ConditionType::Continual, true, false, in_mode);
    const Requirement kept{Formula("Q"), Formula("P"), timing::eventually()};
    Requirement dropped = kept;
    dropped.m_removed = true;
    const Specification original({}, {same, timed, global, kept}, {"P", "m"},
                                 {"Q"}, {"m"});
    const Specification moved({}, {same, retimed, scoped, dropped}, {"P", "m"},
                              {"Q"}, {"m"});
    const std::vector<ChangedRequirementPair> pairs =
        changed_requirement_pairs(moved, original);
    expect(pairs.size() == 3 && pairs[0].m_slot == 1 && pairs[1].m_slot == 2 &&
               pairs[2].m_removed && pairs[2].m_is_guarantee,
           "changed-pairs: the unchanged slot is skipped and the tombstoned "
           "one is marked removed");
    double total = 1.0;
    for (const ChangedRequirementPair& pair : pairs) {
        if (pair.m_removed) {
            continue;
        }
        const double trace = semantic_similarity(
            *pair.m_requirement, *pair.m_other_requirement, k_keyword_bound);
        const double keyword = keyword_order_similarity(
            *pair.m_requirement, *pair.m_other_requirement);
        total += (trace + keyword) / 2.0;
    }
    const double rebuilt = total / 4.0;
    const double scored = semantic_similarity(moved, original, k_keyword_bound);
    expect(std::fabs(rebuilt - scored) < 1e-12,
           "changed-pairs: the mean over the slots is the semantic score");
    expect(changed_requirement_pairs(original, original).empty() &&
               semantic_similarity(original, original, k_keyword_bound) == 1.0,
           "changed-pairs: no pair differs, and the score is 1");
}

// Sets the counting path's budget for one scope. Every exec pays 4-5 ms of
// start-up, so 1 ms abandons any formula not already cached.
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

// A count whose construction times out is unknown, and scores what the worst
// pair scores. The atom names are unique to this test, because the counting
// path memoises the abandonment under them.
TEST(test_semantic_similarity_counting_timeout_scores_zero) {
    const Requirement requirement{Formula("tsz_c & tsz_d"), Formula("tsz_r"),
                                  timing::within_ticks(5)};
    const Requirement other_requirement{Formula("tsz_c & tsz_d"),
                                        Formula("tsz_r | tsz_s"),
                                        timing::within_ticks(5)};
    const std::size_t before = Ltl2tgbaStats::n_timeouts;
    double score = -1.0;
    {
        const ScopedLtl2tgbaTimeout timeout(std::chrono::milliseconds(1));
        score = semantic_similarity(requirement, other_requirement, 5);
    }
    expect(Ltl2tgbaStats::n_timeouts > before,
           "semantic-similarity: the 1 ms budget should abandon the count");
    expect(score == 0.0,
           "semantic-similarity: a timed-out count should score the pair 0");
}

// The regression: a timeout on the original's requirement, which every
// candidate changing that slot shares, once threw for the whole generation
// and aborted the run at max_scoring_failure_rate.
TEST(test_shared_counting_timeout_does_not_abort_scoring) {
    const Formula condition("tst_c & !tst_d");
    const Specification original(
        {}, {Requirement(condition, Formula("tst_r"), timing::within_ticks(6))},
        {"tst_c", "tst_d"}, {"tst_r", "tst_s"});
    std::vector<Specification> population;
    for (const char* response :
         {"tst_r | tst_s", "tst_s", "tst_r & tst_s", "!tst_r"}) {
        population.emplace_back(
            std::vector<Requirement>{},
            std::vector<Requirement>{Requirement(condition, Formula(response),
                                                 timing::within_ticks(6))},
            std::vector<std::string>{"tst_c", "tst_d"},
            std::vector<std::string>{"tst_r", "tst_s"});
    }
    const AggregateWeightedFitnessFunction fitness(
        {{[&original](const Specification& spec) {
              return semantic_similarity(spec, original, 6);
          },
          1.0, "semantic"}});
    const Config cfg;
    std::vector<ScoredSpecification> scored;
    bool aborted = false;
    {
        const ScopedLtl2tgbaTimeout timeout(std::chrono::milliseconds(1));
        try {
            scored = score_population(cfg.runtime, population, fitness);
        } catch (const std::runtime_error&) {
            aborted = true;
        }
    }
    expect(!aborted,
           "semantic-similarity: a counting timeout should not abort scoring");
    expect(scored.size() == population.size(),
           "semantic-similarity: every timed-out candidate should be scored, "
           "not dropped");
}

}  // namespace
