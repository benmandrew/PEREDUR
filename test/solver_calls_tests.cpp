// Tests over the per-mechanism solver-call counts: that a scope tags the
// calls made under it and restores the tag it replaced, that the tag follows
// work onto the global thread pool, and that a runner's counts land under the
// mechanism in force and agree with the tool's own counters.

#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "bounded_async.hpp"
#include "runner/ganak.hpp"
#include "solver_calls.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "thread_pool.hpp"

namespace {

constexpr std::string_view k_test_suite = "solver_calls";

std::size_t total_calls(SolverTool tool) {
    std::size_t total = 0;
    for (std::size_t idx = 0; idx < k_solver_mechanisms; ++idx) {
        total +=
            SolverCallStats::calls(static_cast<SolverMechanism>(idx), tool);
    }
    return total;
}

std::size_t total_cache_hits(SolverTool tool) {
    std::size_t total = 0;
    for (std::size_t idx = 0; idx < k_solver_mechanisms; ++idx) {
        total += SolverCallStats::cache_hits(static_cast<SolverMechanism>(idx),
                                             tool);
    }
    return total;
}

}  // namespace

TEST(test_scope_nests_and_restores) {
    expect(SolverCallScope::current() == SolverMechanism::Unattributed,
           "solver_calls: no scope means unattributed");
    {
        const SolverCallScope outer(SolverMechanism::OutputGate);
        expect(SolverCallScope::current() == SolverMechanism::OutputGate,
               "solver_calls: a scope sets the tag");
        {
            const SolverCallScope inner(SolverMechanism::ScoringStatus);
            expect(SolverCallScope::current() == SolverMechanism::ScoringStatus,
                   "solver_calls: the innermost scope wins");
        }
        expect(SolverCallScope::current() == SolverMechanism::OutputGate,
               "solver_calls: an inner scope restores the outer tag");
    }
    expect(SolverCallScope::current() == SolverMechanism::Unattributed,
           "solver_calls: the outer scope restores unattributed");
}

TEST(test_counts_land_under_the_current_mechanism) {
    const std::size_t before_climb =
        SolverCallStats::calls(SolverMechanism::Climb, SolverTool::Black);
    const std::size_t before_gate = SolverCallStats::cache_hits(
        SolverMechanism::OutputGate, SolverTool::Black);
    {
        const SolverCallScope scope(SolverMechanism::Climb);
        SolverCallStats::record_call(SolverTool::Black);
        SolverCallStats::record_call(SolverTool::Black);
    }
    {
        const SolverCallScope scope(SolverMechanism::OutputGate);
        SolverCallStats::record_cache_hit(SolverTool::Black);
    }
    expect(SolverCallStats::calls(SolverMechanism::Climb, SolverTool::Black) ==
               before_climb + 2,
           "solver_calls: calls count under the scope they were made in");
    expect(SolverCallStats::cache_hits(SolverMechanism::OutputGate,
                                       SolverTool::Black) == before_gate + 1,
           "solver_calls: cache hits count apart from calls");
}

// Every run_bounded_async region and the MRS lookahead run on the global pool,
// so a tag that stayed on the submitting thread would leave nearly every
// scoring call unattributed.
TEST(test_tag_follows_work_onto_the_pool) {
    constexpr std::size_t k_tasks = 32;
    const std::size_t before = SolverCallStats::calls(
        SolverMechanism::ImplicationFilter, SolverTool::Symgame);
    std::vector<SolverMechanism> seen(k_tasks, SolverMechanism::Unattributed);
    {
        const SolverCallScope scope(SolverMechanism::ImplicationFilter);
        run_bounded_async(
            k_tasks, dispatch_window(),
            [](std::size_t) {
                return [] {
                    SolverCallStats::record_call(SolverTool::Symgame);
                    return SolverCallScope::current();
                };
            },
            [&seen](std::size_t idx, SolverMechanism mechanism) {
                seen[idx] = mechanism;
            });
    }
    for (const SolverMechanism mechanism : seen) {
        expect(mechanism == SolverMechanism::ImplicationFilter,
               "solver_calls: a pool task runs under its submitter's tag");
    }
    expect(SolverCallStats::calls(SolverMechanism::ImplicationFilter,
                                  SolverTool::Symgame) == before + k_tasks,
           "solver_calls: each pool task's call counts under that tag");
    // A worker must not keep the tag once its task is done.
    run_bounded_async(
        k_tasks, dispatch_window(),
        [](std::size_t) { return [] { return SolverCallScope::current(); }; },
        [&seen](std::size_t idx, SolverMechanism mechanism) {
            seen[idx] = mechanism;
        });
    for (const SolverMechanism mechanism : seen) {
        expect(mechanism == SolverMechanism::Unattributed,
               "solver_calls: a worker drops the tag after its task");
    }
}

// Against a real runner: one exec and one memo answer of ganak, both under
// the scope, both matched by GanakStats.
TEST(test_runner_counts_agree_with_the_tool_counters) {
    const std::size_t misses = GanakStats::n_cache_misses;
    const std::size_t hits = GanakStats::n_cache_hits;
    const std::size_t calls = total_calls(SolverTool::Ganak);
    const std::size_t cached = total_cache_hits(SolverTool::Ganak);
    const std::size_t semantic_calls = SolverCallStats::calls(
        SolverMechanism::ScoringSemantic, SolverTool::Ganak);
    const std::size_t semantic_hits = SolverCallStats::cache_hits(
        SolverMechanism::ScoringSemantic, SolverTool::Ganak);
    const double cpu = GanakStats::total_cpu_s;
    const double semantic_cpu = SolverCallStats::cpu_s(
        SolverMechanism::ScoringSemantic, SolverTool::Ganak);
    {
        const SolverCallScope scope(SolverMechanism::ScoringSemantic);
        // A seed no other test uses keeps the first call a miss.
        constexpr unsigned k_seed = 7919;
        (void)run_ganak_on_formula("(sc_a | sc_b) & !sc_c", k_seed);
        (void)run_ganak_on_formula("(sc_a | sc_b) & !sc_c", k_seed);
    }
    expect(GanakStats::n_cache_misses == misses + 1 &&
               GanakStats::n_cache_hits == hits + 1,
           "solver_calls: the formula runs once and is then memoised");
    expect(total_calls(SolverTool::Ganak) - calls ==
               GanakStats::n_cache_misses - misses,
           "solver_calls: ganak's calls sum to its exec count");
    expect(total_cache_hits(SolverTool::Ganak) - cached ==
               GanakStats::n_cache_hits - hits,
           "solver_calls: ganak's cache hits sum to its memo answers");
    expect(
        SolverCallStats::calls(SolverMechanism::ScoringSemantic,
                               SolverTool::Ganak) == semantic_calls + 1 &&
            SolverCallStats::cache_hits(SolverMechanism::ScoringSemantic,
                                        SolverTool::Ganak) == semantic_hits + 1,
        "solver_calls: both land under the scope in force");
    // The exec's CPU, read from its rusage, lands under the scope too; the
    // memo answer adds none.
    const double added = GanakStats::total_cpu_s - cpu;
    const double attributed =
        SolverCallStats::cpu_s(SolverMechanism::ScoringSemantic,
                               SolverTool::Ganak) -
        semantic_cpu;
    expect(added > 0.0, "solver_calls: the ganak exec's CPU is measured");
    expect(std::abs(attributed - added) <= 1e-6,
           "solver_calls: the exec's CPU counts under the scope in force");
}

TEST(test_cpu_lands_under_the_current_mechanism) {
    const double before =
        SolverCallStats::cpu_s(SolverMechanism::Climb, SolverTool::Ltlsynt);
    {
        const SolverCallScope scope(SolverMechanism::Climb);
        SolverCallStats::record_cpu(SolverTool::Ltlsynt, 0.25);
        SolverCallStats::record_cpu(SolverTool::Ltlsynt, 0.5);
        // An unmeasured exec reports no time and adds nothing.
        SolverCallStats::record_cpu(SolverTool::Ltlsynt, 0.0);
    }
    expect(std::abs(SolverCallStats::cpu_s(SolverMechanism::Climb,
                                           SolverTool::Ltlsynt) -
                    (before + 0.75)) <= 1e-9,
           "solver_calls: CPU seconds add under the scope they were spent in");
}

TEST(test_names_match_the_manifest_keys) {
    expect(std::string(solver_tool_name(SolverTool::ControllerCheck)) ==
               "controller_check",
           "solver_calls: tools use their tool_calls row names");
    expect(filter_mechanism("vacuity") == SolverMechanism::FilterVacuity &&
               filter_mechanism("assumption-vacuity") ==
                   SolverMechanism::FilterAssumptionVacuity &&
               filter_mechanism("bloat") == SolverMechanism::FilterOther,
           "solver_calls: filters map by their correctness-table names");
    expect(
        objective_mechanism("status") == SolverMechanism::ScoringStatus &&
            objective_mechanism("semantic") ==
                SolverMechanism::ScoringSemantic &&
            objective_mechanism("syntactic") == SolverMechanism::ScoringOther,
        "solver_calls: objectives map by their registered names");
    std::vector<std::string> names;
    for (std::size_t idx = 0; idx < k_solver_mechanisms; ++idx) {
        const std::string name =
            solver_mechanism_name(static_cast<SolverMechanism>(idx));
        for (const std::string& earlier : names) {
            expect(name != earlier, "solver_calls: mechanism names differ");
        }
        names.push_back(name);
    }
}
