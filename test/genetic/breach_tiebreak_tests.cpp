#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fixtures.hpp"
#include "genetic/breach_tiebreak.hpp"
#include "genetic/nsga2.hpp"
#include "genetic/scored.hpp"
#include "runner/breach.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "runner/symbolic.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"

namespace {

constexpr std::string_view k_test_suite = "breach_tiebreak";

BreachQuery query(const std::string& formula, const std::string& guarantees) {
    return {formula, guarantees, {"e"}, {"v"}, {}};
}

BreachResult answer_of(const std::optional<BreachResult>& outcome) {
    if (!outcome.has_value()) {
        fail("breach: the tool gives no answer");
    }
    return *outcome;
}

double play_of(const BreachQuery& asked) {
    return answer_of(run_breach(asked)).m_play;
}

tlsf::Specification tlsf_spec(const std::string& semantics,
                              const std::string& guarantee) {
    return tlsf::parse(R"(INFO { TITLE: "t" DESCRIPTION: "t" SEMANTICS: )" +
                       semantics +
                       " TARGET: Mealy } MAIN { INPUTS { e; } OUTPUTS { v; } "
                       "GUARANTEE { " +
                       guarantee + "; G (v -> v); } }");
}

Scored<tlsf::Specification> scored(const tlsf::Specification& spec,
                                   double status) {
    Scored<tlsf::Specification> out;
    out.specification = spec;
    out.objectives = {0.5, 0.5, status};
    return out;
}

// --- run_breach ---

TEST(test_breach_play_is_the_chance_of_a_broken_prefix) {
    // Right by luck in each of rounds 2 to 5, so broken with 1 - 2^-4.
    expect(play_of(query("G(v <-> X e)", "G(v <-> X e)")) == 0.9375,
           "breach: predicting the next input fails with chance 15/16");
    expect(play_of(query("G F e", "G F e")) == 0.0,
           "breach: a loss by liveness breaks no prefix");
    // The last round of five needs two more to show.
    expect(play_of(query("v <-> X X X X X X e", "v <-> X X X X X X e")) == 0.0,
           "breach: a loss past the depth is not seen");
}

// The environment must keep its own assumption, G e, to break a guarantee.
TEST(test_breach_counts_only_states_the_environment_wins) {
    const BreachResult answer =
        answer_of(run_breach(query("(G e) -> (G e & G !v)", "G e & G !v")));
    expect(answer.m_realizable,
           "breach: dropping e breaks the assumption first");
    expect(answer.m_play == 0.0, "breach: a realizable formula has no breach");
}

TEST(test_breach_memo_is_shared_up_to_renaming) {
    const BreachQuery first{
        "G(qv <-> X qe)", "G(qv <-> X qe)", {"qe"}, {"qv"}, {}};
    const BreachQuery renamed{
        "G(rv <-> X re)", "G(rv <-> X re)", {"re"}, {"rv"}, {}};
    // Names of its own: formula_key memoises a formula by the sizes of the
    // two lists, which are fixed across a run.
    const BreachQuery swapped{
        "G(sv <-> X se)", "G(sv <-> X se)", {"sv"}, {"se"}, {}};
    expect(breach_key(first) == breach_key(renamed),
           "breach: a renaming within the sides keeps the key");
    expect(breach_key(first) != breach_key(swapped),
           "breach: swapping the sides changes the key");
    const std::optional<BreachResult> filled = run_breach(first);
    const std::size_t execs = BreachStats::n_execs;
    const std::optional<BreachResult> recalled = run_breach(renamed);
    expect(BreachStats::n_execs == execs,
           "breach: the renamed query runs nothing");
    expect(answer_of(filled).m_play == answer_of(recalled).m_play,
           "breach: the memo gives the same play");
    // Same pair of formulas, the other way round.
    expect(breach_key(query("F e", "G v")) != breach_key(query("G v", "F e")),
           "breach: the key tells the formula from the guarantees");
}

// Each section and semantics puts its conjuncts elsewhere in the query, so the
// two constructions agree only if every role is right.
TEST(test_breach_from_conjuncts_matches_the_whole_formula) {
    const std::vector<std::string> bodies = {
        R"(INITIALLY { !e; } PRESET { !v; } REQUIRE { e -> X !e; }
           ASSERT { v -> X e; } GUARANTEE { G F v; })",
        "ASSUME { G F e; } ASSERT { v <-> X e; }",
        "PRESET { v; } ASSUME { F G e; } GUARANTEE { F G v; G (v -> X !v); }",
        "REQUIRE { !e; } ASSERT { !v; X e; }",
        "INITIALLY { e; } GUARANTEE { G (v <-> X X e); }",
    };
    for (const char* const semantics :
         {"Mealy", "Mealy,Strict", "Moore", "Moore,Strict"}) {
        for (const std::string& body : bodies) {
            const tlsf::Specification spec = tlsf::parse(
                R"(INFO { TITLE: "t" DESCRIPTION: "t" SEMANTICS: )" +
                std::string(semantics) +
                " TARGET: Mealy } MAIN { INPUTS { e; } OUTPUTS { "
                "v; } " +
                body + " }");
            BreachQuery asked{spec.to_game_ltl(),
                              spec.guarantee_game_ltl(),
                              spec.m_inputs,
                              spec.m_outputs,
                              {}};
            const BreachResult whole = answer_of(run_breach(asked));
            asked.m_conjuncts =
                symbolic::breach_conjuncts(tlsf::specification_sides(spec));
            expect(!asked.m_conjuncts.empty(), "breach: the sides give roles");
            const std::size_t fallbacks = BreachStats::n_fallbacks;
            const BreachResult built = answer_of(run_breach(asked));
            const std::string where = std::string(semantics) + ": " + body;
            expect(BreachStats::n_fallbacks == fallbacks,
                   "breach: the conjuncts give a game, " + where);
            expect(built.m_realizable == whole.m_realizable,
                   "breach: the constructions give one verdict, " + where);
            expect(std::abs(built.m_play - whole.m_play) < 1e-9,
                   "breach: the constructions give one play, " + where);
        }
    }
}

TEST(test_breach_keeps_each_conjuncts_automaton) {
    BreachQuery first = query("G(kv <-> X ke)", "G(kv <-> X ke)");
    first.m_conjuncts = {{"GD", "G(kv <-> X ke)"}};
    run_breach(first);
    BreachQuery second =
        query("(G(kv <-> X ke)) & (G F kv)", "(G(kv <-> X ke)) & (G F kv)");
    second.m_conjuncts = {{"GD", "G(kv <-> X ke)"}, {"GD", "G F kv"}};
    const std::size_t hits = BreachStats::n_conjunct_hits;
    const std::size_t execs = BreachStats::n_execs;
    run_breach(second);
    expect(BreachStats::n_conjunct_hits == hits + 1,
           "breach: the shared conjunct is held");
    expect(BreachStats::n_execs == execs + 2,
           "breach: one run for the new conjunct and one for the game");
}

TEST(test_breach_falls_back_to_the_whole_formula) {
    BreachQuery asked = query("G(v <-> X X X e)", "G(v <-> X X X e)");
    asked.m_conjuncts = {{"GD", "G("}};
    const std::size_t fallbacks = BreachStats::n_fallbacks;
    expect(answer_of(run_breach(asked)).m_play > 0.0,
           "breach: the whole formula answers for a conjunct it cannot read");
    expect(BreachStats::n_fallbacks == fallbacks + 1,
           "breach: it counts a fallback");
}

TEST(test_breach_failure_is_undecided) {
    const std::size_t errors = BreachStats::n_errors;
    expect(!run_breach(query("G(", "G v")).has_value(),
           "breach: a formula the tool cannot parse has no answer");
    expect(BreachStats::n_errors == errors + 1, "breach: it counts an error");
    expect(!run_breach(query("G(", "G v")).has_value() &&
               BreachStats::n_errors == errors + 1,
           "breach: and is not asked again");
}

// The fork server answers with the same code as the binary.
TEST(test_breach_through_the_fork_server) {
    if (!configure_spot_server(true, false)) {
        return;
    }
    const std::size_t served =
        tool_server_stats(ToolServerSlot::Spot).n_requests.load();
    const double play = play_of(query("G(v <-> X X e)", "G(v <-> X X e)"));
    const std::size_t after =
        tool_server_stats(ToolServerSlot::Spot).n_requests.load();
    configure_spot_server(false);
    expect(after == served + 1, "breach: the fork server takes the query");
    expect(play == 0.875, "breach: and plays rounds 3 to 5");
}

// --- refined_statuses ---

TEST(test_refined_statuses_keep_the_order_of_unequal_statuses) {
    const std::vector<double> refined = refined_statuses(
        {0.5, 0.5, 0.5, 0.6, 1.0}, {0.0, 0.5, std::nullopt, 1.0, std::nullopt});
    expect(refined[0] > refined[1] && refined[1] > refined[2],
           "refined: a lower play ranks higher, an absent one last");
    expect(refined[2] == 0.5 && refined[3] == 0.6 && refined[4] == 1.0,
           "refined: an absent play or a play of 1 adds nothing");
    expect(refined[0] < refined[3],
           "refined: the best of a level stays below the next level");
}

// --- breach_refined_statuses ---

TEST(test_breach_refines_only_tied_candidates) {
    const std::string now = "G (v <-> X e)";
    const std::string later = "G (v <-> X X X X e)";
    const std::vector<Scored<tlsf::Specification>> population = {
        scored(tlsf_spec("Mealy", now), 0.5),
        scored(tlsf_spec("Mealy", later), 0.5),
        scored(tlsf_spec("Mealy", "G (v <-> X X e)"), 0.25),
        scored(tlsf_spec("Mealy", "F (v && !v)"), 0.0)};
    const std::size_t queries = BreachTiebreakStats::n_queries;
    const std::vector<double> refined = breach_refined_statuses(population, 2);
    expect(refined[1] > refined[0] && refined[0] > 0.5,
           "tie-break: the later breach ranks higher");
    expect(refined[2] == 0.25 && refined[3] == 0.0,
           "tie-break: an untied candidate keeps its status");
    expect(BreachTiebreakStats::n_queries == queries + 2,
           "tie-break: only the tied candidates are asked about");
}

TEST(test_breach_asks_nothing_of_one_query_alone) {
    const tlsf::Specification spec = tlsf_spec("Mealy", "G (v <-> X e)");
    const std::size_t queries = BreachTiebreakStats::n_queries;
    const std::vector<double> refined =
        breach_refined_statuses<tlsf::Specification>(
            {scored(spec, 0.5), scored(spec, 0.5)}, 2);
    expect(refined[0] == 0.5 && refined[1] == 0.5 &&
               BreachTiebreakStats::n_queries == queries,
           "tie-break: copies of one specification stay tied");
}

// A realizable game under a status below 1 is an ill-separated specification,
// which must not be ranked first for having a play of 0.
TEST(test_breach_gives_a_realizable_game_nothing) {
    const std::vector<Scored<tlsf::Specification>> population = {
        scored(tlsf_spec("Mealy", "G (v <-> e)"), 0.5),
        scored(tlsf_spec("Mealy", "G (v <-> X e)"), 0.5)};
    const std::vector<double> refined = breach_refined_statuses(population, 2);
    expect(refined[0] == 0.5 && refined[1] > 0.5,
           "tie-break: the realizable game is the last of its level");
}

// A Moore system moves before it reads, which v <-> e needs the Mealy one for.
TEST(test_breach_reads_moore_semantics) {
    const std::vector<Scored<tlsf::Specification>> population = {
        scored(tlsf_spec("Moore", "G (v <-> e)"), 0.5),
        scored(tlsf_spec("Moore", "G (v <-> X X X e)"), 0.5)};
    const std::size_t realizable = BreachTiebreakStats::n_realizable;
    const std::vector<double> refined = breach_refined_statuses(population, 2);
    expect(BreachTiebreakStats::n_realizable == realizable,
           "tie-break: neither game is realizable under Moore");
    expect(refined[1] > refined[0], "tie-break: the later breach ranks higher");
}

// --- nsga2_sort with a refined objective ---

TEST(test_nsga2_refined_objective_ranks_and_is_not_stored) {
    std::vector<Scored<tlsf::Specification>> population = {
        scored(tlsf_spec("Mealy", "G v"), 0.5),
        scored(tlsf_spec("Mealy", "G !v"), 0.5)};
    Nsga2Options options;
    options.refined = {0.5, 0.6};
    options.refined_objective = 2;
    const tlsf::Specification better = population[1].specification;
    nsga2_sort(population, {}, options);
    expect(population[0].specification == better && population[0].rank == 0 &&
               population[1].rank == 1,
           "nsga2: the refined objective decides the fronts");
    expect(population[0].objectives[2] == 0.5,
           "nsga2: the stored objective is unchanged");
}

}  // namespace
