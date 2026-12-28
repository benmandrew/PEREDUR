#include "reports.hpp"

#include <sys/resource.h>

#include <array>
#include <cstddef>
#include <iomanip>
#include <iostream>

#include "filter/implication.hpp"
#include "filter/well_separation.hpp"
#include "fitness/function.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/status.hpp"
#include "genetic/accumulator.hpp"
#include "genetic/breach_tiebreak.hpp"
#include "genetic/climb.hpp"
#include "genetic/demotion.hpp"
#include "genetic/diversity.hpp"
#include "genetic/generation.hpp"
#include "genetic/mutation.hpp"
#include "genetic/order_crossover.hpp"
#include "genetic/pipeline.hpp"
#include "runner/black.hpp"
#include "runner/breach.hpp"
#include "runner/ganak.hpp"
#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"

// Silent when nothing was dropped, so a clean run's output is unchanged and
// any drop at all stands out.
namespace {

// The candidates a per-generation filter rejected because its check threw.
// Printed with the scoring report, and on the same terms: a rejection costs a
// candidate the run asked for, which must not pass for a clean sweep.
void print_filter_error_report() {
    if (FilterErrorStats::n_rejected == 0) {
        return;
    }
    std::cout << "\nFilter error report:\n"
              << FilterErrorStats::n_rejected
              << " candidate(s) rejected after a filter check threw.\n";
    for (const auto& [reason, count] : FilterErrorStats::reasons) {
        std::cout << "  " << std::setw(6) << count << "x  " << reason << "\n";
    }
    if (FilterErrorStats::n_reasons_elided > 0) {
        std::cout << "  (" << FilterErrorStats::n_reasons_elided
                  << " further failure(s) with other messages not listed)\n";
    }
}

}  // namespace

void print_scoring_report() {
    print_filter_error_report();
    if (ScoringStats::n_dropped == 0) {
        return;
    }
    std::cout << "\nScoring report:\n"
              << ScoringStats::n_dropped
              << " individual(s) dropped after a fitness function threw. These "
                 "were excluded from their generation rather than scored.\n";
    for (const auto& [reason, count] : ScoringStats::reasons) {
        std::cout << "  " << std::setw(6) << count << "x  " << reason << "\n";
    }
    if (ScoringStats::n_reasons_elided > 0) {
        std::cout << "  (" << ScoringStats::n_reasons_elided
                  << " further failure(s) with other messages not listed)\n";
    }
}

// Every memo in the run, with the hit rate each one actually reached. The
// per-tool rows above cannot carry this: several caches sit in front of one
// tool, and two of them (the satisfiability cache and the fitness cache) sit
// in front of no single tool at all.
void print_cache_report() {
    auto print_row = [](const char* name, std::size_t hits,
                        std::size_t misses) {
        const std::size_t lookups = hits + misses;
        const double rate = lookups > 0 ? 100.0 * static_cast<double>(hits) /
                                              static_cast<double>(lookups)
                                        : 0.0;
        std::cout << std::left << std::setw(18) << name << std::right
                  << std::setw(9) << lookups << " lookups  " << std::setw(8)
                  << misses << " misses  " << std::fixed << std::setprecision(1)
                  << std::setw(5) << rate << "% hit\n";
    };
    std::cout << "\nCache report:\n";
    print_row("fitness", FitnessCacheStats::n_hits,
              FitnessCacheStats::n_misses);
    print_row("satisfiability", SatisfiabilityChecker::n_cache_hits,
              SatisfiabilityChecker::n_cache_misses);
    print_row("realizability", RealizabilityChecker::n_cache_hits,
              RealizabilityChecker::n_cache_misses);
    print_row("count_traces", CountTracesStats::n_hits,
              CountTracesStats::n_misses);
    print_row("ltl2tgba", Ltl2tgbaStats::n_cache_hits,
              Ltl2tgbaStats::n_cache_misses);
    print_row("ganak", GanakStats::n_cache_hits, GanakStats::n_cache_misses);
    print_row("remove_wm", LtlfiltStats::n_remove_wm_hits,
              LtlfiltStats::n_remove_wm_execs);
    print_row("spot_satisfiable", 0, LtlfiltStats::n_satisfiable_execs);
    if (RealizabilityChecker::n_subsumed > 0) {
        std::cout << "realizability queries answered by monotone subsumption "
                     "rather than by an exec: "
                  << RealizabilityChecker::n_subsumed << "\n";
    }
    if (RealizabilityChecker::n_rule_subsumed > 0) {
        std::cout << "realizability queries answered by ordering the "
                     "requirements they replaced: "
                  << RealizabilityChecker::n_rule_subsumed << "\n";
    }
    if (RealizabilityChecker::n_satisfiability_routed > 0) {
        std::cout << "realizability queries over no inputs answered by "
                     "satisfiability rather than by ltlsynt: "
                  << RealizabilityChecker::n_satisfiability_routed << "\n";
    }
    const std::size_t symbolic_runs =
        SymbolicStats::n_decided + SymbolicStats::n_declined +
        SymbolicStats::n_errors + SymbolicStats::n_timeouts;
    if (symbolic_runs > 0 || SymbolicStats::n_screened > 0) {
        std::cout << "realizability queries decided by the symbolic backend: "
                  << SymbolicStats::n_decided << " of " << symbolic_runs
                  << " run (" << SymbolicStats::n_declined << " declined, "
                  << SymbolicStats::n_screened +
                         SymbolicStats::n_cached_declines
                  << " not sent, " << SymbolicStats::n_timeouts
                  << " timed out, " << SymbolicStats::n_errors << " errors)\n";
    }
    if (SymbolicStats::n_escalations > 0) {
        std::cout << "realizability queries escalated from ltlsynt to the "
                     "symbolic backend: "
                  << SymbolicStats::n_escalations_decided << " of "
                  << SymbolicStats::n_escalations << " decided";
        if (SymbolicStats::escalation_stopped) {
            std::cout << "; escalation stopped after "
                      << SymbolicStats::n_escalations_at_stop;
        }
        std::cout << "\n";
    }
    if (ControllerReuseStats::n_attempts > 0) {
        std::cout << "realizability queries answered by a stored controller: "
                  << ControllerReuseStats::n_hits << " of "
                  << ControllerReuseStats::n_attempts << " tried ("
                  << ControllerReuseStats::n_guarantees_checked
                  << " guarantees checked, "
                  << ControllerReuseStats::n_verdict_hits << " recalled, "
                  << ControllerReuseStats::n_stored << " controllers stored)\n";
    }
}

void print_diagnostics_report() {
    // timeouts has no default argument on purpose: it used to, and three of
    // the five rows quietly took it, so the counts they were keeping never
    // reached the report. Every tool has the counter; make every caller say so.
    auto print_row = [](const char* name, std::size_t calls, double total_s,
                        std::size_t cache_hits, std::size_t timeouts) {
        const double avg_s =
            calls > 0 ? total_s / static_cast<double>(calls) : 0.0;
        std::cout << std::left << std::setw(12) << name << std::right
                  << std::setw(6) << calls << " calls  " << std::fixed
                  << std::setprecision(3) << std::setw(8) << total_s
                  << "s total  " << std::setw(8) << avg_s << "s avg";
        if (cache_hits > 0) {
            std::cout << "  (+" << cache_hits << " cache hits)";
        }
        if (timeouts > 0) {
            std::cout << "  (" << timeouts << " timeouts)";
        }
        std::cout << "\n";
    };
    std::cout << "\nTool timing report:\n";
    print_row("ltl2tgba", Ltl2tgbaStats::n_cache_misses,
              Ltl2tgbaStats::total_time_s, Ltl2tgbaStats::n_cache_hits,
              Ltl2tgbaStats::n_timeouts);
    // Every ltlfilt exec, over both counted entry points. Reporting one
    // pass's misses here divided total_time_s, which covers spot_satisfiable
    // too, by a fraction of the calls it is over.
    print_row("ltlfilt", LtlfiltStats::n_execs(), LtlfiltStats::total_time_s,
              LtlfiltStats::n_remove_wm_hits, LtlfiltStats::n_timeouts);
    print_row("ltlsynt", RealizabilityChecker::n_cache_misses,
              RealizabilityChecker::total_time_s,
              RealizabilityChecker::n_cache_hits,
              RealizabilityChecker::n_timeouts);
    print_row("black", SatisfiabilityChecker::n_black_calls,
              SatisfiabilityChecker::total_time_s,
              SatisfiabilityChecker::n_cache_hits,
              SatisfiabilityChecker::n_timeouts);
    // The controller store's ltl2tgba and autfilt execs, kept apart from the
    // counting path's ltl2tgba row.
    print_row("ctl-check", ControllerReuseStats::n_execs,
              ControllerReuseStats::total_time_s,
              ControllerReuseStats::n_verdict_hits,
              ControllerReuseStats::n_timeouts);
    // Untimed, so there is never a timeout to report.
    print_row("ganak", GanakStats::n_cache_misses, GanakStats::total_time_s,
              GanakStats::n_cache_hits, 0);
    if (Ltl2tgbaStats::n_tautology_substitutions > 0) {
        std::cout << "\nltl2tgba tautology substitutions (SPOT exit-2 bug, "
                     "treated as trivially true): "
                  << Ltl2tgbaStats::n_tautology_substitutions << "\n";
    }
    if (Ltl2tgbaStats::n_killed > 0) {
        std::cout << "\nltl2tgba counts killed by a signal (scored as "
                     "unknown): "
                  << Ltl2tgbaStats::n_killed << "\n";
    }
    if (RealizabilityChecker::n_capability_errors > 0) {
        std::cout << "\nltlsynt queries past SPOT's acceptance-set limit "
                     "(resolved as undecided): "
                  << RealizabilityChecker::n_capability_errors << "\n";
    }
    if (WellSeparationStats::n_errors > 0) {
        std::cout << "\nWell-separation queries that raised (resolved as "
                     "undecided, candidate dropped): "
                  << WellSeparationStats::n_errors << "\n";
    }
    if (ImplicationFilterStats::n_errors > 0) {
        std::cout << "\nImplication queries that raised (resolved as "
                     "undecided): "
                  << ImplicationFilterStats::n_errors << "\n";
    }
    if (ClimbStats::n_gate_errors > 0) {
        std::cout << "\nOutput climb gate checks that raised (step refused): "
                  << ClimbStats::n_gate_errors << "\n";
    }
    std::cout << "\nConstant-folded (decided by ltlfilt, no black call): "
              << SatisfiabilityChecker::n_constant_folded << "\n";
    std::cout << "Decided by SPOT: " << SatisfiabilityChecker::n_spot_decided
              << "\n";
    std::cout << "black calls (escalations, model probes): "
              << SatisfiabilityChecker::n_black_calls << "\n";
    std::cout << "Implications refuted by a black model (SPOT undecided "
                 "at its first look): "
              << SatisfiabilityChecker::n_model_probe_sat << "\n";
    std::cout << "Not escalated (SPOT undecided, black would exhaust its "
                 "bound): "
              << SatisfiabilityChecker::n_escalations_declined << "\n";
    std::cout << "Weak-operator queries left unresolved (ltlfilt could not "
                 "rewrite W/M, black is unsound on them): "
              << SatisfiabilityChecker::n_weak_operator_unresolved << "\n";
    std::cout << "\nMRS whole-specification screen: "
              << MrsScreenStats::n_screened << " screened, "
              << MrsScreenStats::n_unsatisfiable << " unsatisfiable, "
              << MrsScreenStats::n_undecided << " undecided\n";
    std::cout << "MRS walk lookahead: " << MrsSpeculationStats::n_issued
              << " issued, " << MrsSpeculationStats::n_started << " started, "
              << MrsSpeculationStats::n_consumed << " consumed by the walk, "
              << MrsSpeculationStats::n_killed << " killed once unreachable\n";
    constexpr std::array<const char*, k_order_crossover_kinds> k_kind_names = {
        "join", "meet", "relink"};
    std::cout << "Order crossover (attempted / proved / scored realizable):";
    for (std::size_t kind = 0; kind < k_order_crossover_kinds; ++kind) {
        std::cout << (kind == 0 ? " " : ", ") << k_kind_names[kind] << " "
                  << OrderCrossoverStats::n_attempted[kind] << " / "
                  << OrderCrossoverStats::n_proved[kind] << " / "
                  << OrderCrossoverStats::n_realizable[kind];
    }
    std::cout << "\n";
    std::cout << "\nAccumulated repairs the final population lost: "
              << AccumulatorStats::n_contributed << "\n";
    std::cout << "Mutations: " << MutationStats::n_mutations << ", "
              << MutationStats::n_slot_draws << " reaching the slot draw, "
              << SlotTargetingStats::n_targeted
              << " drawn from a blame-targeted slot list\n";
    std::cout << "Candidates demoted as proved weaker than another realizable "
                 "one: "
              << DemotionStats::n_demoted
              << ", removed: " << DemotionStats::n_removed
              << ", removal fallbacks: " << DemotionStats::n_removal_fallbacks
              << "\n";
    std::cout << "Survivor selections: " << SurvivorSelectionStats::n_selections
              << ", " << SurvivorSelectionStats::n_truncated << " truncated, "
              << SurvivorSelectionStats::n_replicated
              << " replicated, distinct pool sizes summing to "
              << SurvivorSelectionStats::pool_size_sum << "\n";
    if (DemotionStats::final_front.has_value()) {
        std::cout << "Final first front: "
                  << DemotionStats::final_front->n_members << " members, "
                  << DemotionStats::final_front->n_realizable << " realizable, "
                  << DemotionStats::final_front->n_gutted
                  << " proved weaker than another realizable member\n";
    }
    std::cout << "Specification crowding: "
              << SpecificationCrowdingStats::n_sorts << " sorts, "
              << SpecificationCrowdingStats::n_cut_fronts
              << " cut fronts filled farthest-point, "
              << SpecificationCrowdingStats::n_distances << " distances\n";
    std::cout << "Novelty: " << NoveltyStats::n_evaluations << " evaluations, "
              << NoveltyStats::n_checks
              << " rule checks against accumulated repairs ("
              << NoveltyStats::n_implied << " proved), "
              << NoveltyStats::n_covered
              << " realizable candidates implied by a repair\n";
    std::cout << "Novelty tie-break: " << NoveltyTiebreakStats::n_sorts
              << " sorts, " << NoveltyTiebreakStats::n_evaluations
              << " evaluations, " << NoveltyTiebreakStats::n_reordered
              << " reordered against crowding alone, "
              << NoveltyTiebreakStats::n_survivors_changed
              << " survivor sets changed\n";
    std::cout << "Breach tie-break: " << BreachTiebreakStats::n_sorts
              << " sorts, " << BreachTiebreakStats::n_tied
              << " tied candidates over " << BreachTiebreakStats::n_queries
              << " queries (" << BreachStats::n_execs << " execs), "
              << BreachTiebreakStats::n_undecided << " undecided, "
              << BreachTiebreakStats::n_realizable << " realizable games, "
              << BreachStats::n_conjunct_hits << " of "
              << BreachStats::n_conjuncts << " conjunct automata held, "
              << BreachStats::n_fallbacks << " fallbacks\n";
    std::cout << "Slot coverage: " << SlotCoverageStats::n_draws
              << " slot draws with coverage counts, "
              << SlotCoverageStats::n_weighted << " weighted\n";
    std::cout << "Spread seed population: " << SpreadInitStats::n_seeded
              << " weakenings over " << SpreadInitStats::n_targets << " slots, "
              << SpreadInitStats::n_failed << " left as the original\n";
    std::cout << "Flip lineage: " << FlipLineageStats::n_flips
              << " flips recorded, " << FlipLineageStats::n_tabu
              << " slots gone tabu, " << FlipLineageStats::n_skipped
              << " draws skipping a tabu slot, "
              << FlipLineageStats::n_fallbacks << " with every slot tabu, "
              << FlipLineageStats::n_sideways << " sideways rewrites ("
              << FlipLineageStats::n_sideways_kept << " kept)\n";
    if (ClimbStats::n_climbed > 0) {
        std::cout << "Output climb: " << ClimbStats::n_climbed
                  << " repairs climbed, " << ClimbStats::n_steps_tried
                  << " steps tried, " << ClimbStats::n_steps_accepted
                  << " accepted, " << ClimbStats::n_queries << " queries, "
                  << ClimbStats::n_ltlsynt_execs << " ltlsynt execs, "
                  << ClimbStats::wall_s << " s\n"
                  << "Output climb answers: " << ClimbStats::n_memo_hits
                  << " memo, " << ClimbStats::n_subsumed << " subsumed, "
                  << ClimbStats::n_rule_subsumed << " rule-subsumed, "
                  << ClimbStats::n_satisfiability_routed
                  << " satisfiability-routed, " << ClimbStats::n_controller_hits
                  << " stored controller, " << ClimbStats::n_ltlsynt_execs
                  << " ltlsynt\n";
    }
    std::cout << "Direction gate: " << DirectionGateStats::n_forbidden
              << " forbidden rewrites returned to the parent, "
              << DirectionGateStats::n_steps << " steps towards the original ("
              << DirectionGateStats::n_bisected << " bisected, "
              << DirectionGateStats::n_steps_realizable
              << " scored realizable)\n";
    std::cout << "Step scaling: " << StepScalingStats::n_scaled
              << " mutations scaled, " << StepScalingStats::n_large
              << " large moves and " << StepScalingStats::n_small
              << " single edges taken; " << StepScalingStats::n_unscaled
              << " unscaled, with " << StepScalingStats::n_unscaled_large
              << " large moves and " << StepScalingStats::n_unscaled_small
              << " single edges\n";
    std::cout << "Parent-verdict stage: " << ParentVerdictStats::n_dropped
              << " proved strengthenings of an unrealizable parent dropped, "
              << ParentVerdictStats::n_unproved
              << " kept with the parent's verdict undecided\n";
    print_cache_report();
    std::cout << "\nFitness cache: " << FitnessCacheStats::n_hits << " hits / "
              << FitnessCacheStats::n_misses << " misses\n";
}

// Reports where CPU actually went: this process's own code (all threads) vs.
// the external CLI tools (separate child processes). getrusage gives the
// authoritative self/children split; the per-tool rows are attributed from
// each wrapper's wait4() and should sum to roughly the children total (the
// remainder is uninstrumented children, e.g. ltlfilt's equivalence check).
void print_cpu_report(double wall_s) {
    auto secs = [](const timeval& tval) {
        return static_cast<double>(tval.tv_sec) +
               (static_cast<double>(tval.tv_usec) / 1e6);
    };
    struct rusage self_ru{};
    struct rusage child_ru{};
    getrusage(RUSAGE_SELF, &self_ru);
    getrusage(RUSAGE_CHILDREN, &child_ru);
    const double self_cpu = secs(self_ru.ru_utime) + secs(self_ru.ru_stime);
    // Under runtime.spot_server the tools are children of the server's
    // zygote, which peredur never reaps, and under runtime.black_server the
    // solves run in a server peredur reaps only when it discards one, so
    // their CPU is missing from RUSAGE_CHILDREN and is added from what the
    // replies reported. The Spot server never reaps its zygote, and a reaped
    // black server's reported CPU is taken back out (ToolServerStats), so
    // nothing is counted twice.
    const double child_cpu =
        secs(child_ru.ru_utime) + secs(child_ru.ru_stime) + tool_server_cpu_s();
    const double total_cpu = self_cpu + child_cpu;

    auto pct = [total_cpu](double part) {
        return total_cpu > 0.0 ? 100.0 * part / total_cpu : 0.0;
    };
    auto line = [&pct](const char* name, double cpu_s) {
        std::cout << std::left << std::setw(20) << name << std::right
                  << std::fixed << std::setprecision(3) << std::setw(9) << cpu_s
                  << "s cpu  " << std::setprecision(1) << std::setw(5)
                  << pct(cpu_s) << "%\n";
    };

    std::cout << "\nCPU attribution (wall " << std::fixed
              << std::setprecision(3) << wall_s << "s, total cpu " << total_cpu
              << "s):\n";
    line("your code", self_cpu);
    line("CLI tools (total)", child_cpu);
    std::cout << "  per tool:\n";
    line("  ltl2tgba", Ltl2tgbaStats::total_cpu_s);
    line("  ltlfilt", LtlfiltStats::total_cpu_s);
    line("  ltlsynt", RealizabilityChecker::total_cpu_s);
    line("  black", SatisfiabilityChecker::total_cpu_s);
    line("  ganak", GanakStats::total_cpu_s);
    line("  ctl-check", ControllerReuseStats::total_cpu_s);
    const double attributed =
        Ltl2tgbaStats::total_cpu_s + LtlfiltStats::total_cpu_s +
        RealizabilityChecker::total_cpu_s + SatisfiabilityChecker::total_cpu_s +
        GanakStats::total_cpu_s + ControllerReuseStats::total_cpu_s;
    line("  unattributed", child_cpu - attributed);
}
