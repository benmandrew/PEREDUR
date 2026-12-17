#pragma once

/// @file
/// The `[genetic]` section: population, budget and selection.

#include <cstddef>

#include "config/enums.hpp"

/// Population, budget and selection (`[genetic]`).
struct GeneticConfig {
    std::size_t generations = 10;
    /// Offspring budget for the whole run under
    /// `termination = "individuals"`, ignored under Generations. Zero is
    /// rejected in that mode rather than meaning unlimited.
    ///
    /// An offspring counts when it differs from the parent it was bred from,
    /// which is what AuRUS counts, so a slot whose draws both declined costs
    /// nothing on either side.
    std::size_t max_individuals = 0;
    /// Wall-clock deadline for the whole run in seconds; zero is no deadline.
    /// Independent of @ref termination, and honoured under both.
    ///
    /// The search stops at the first generation boundary or bred offspring past
    /// the deadline and then writes its output normally. A run killed from
    /// outside leaves no `run.json`. Filters, scoring and the final gate are
    /// not interrupted, so a run overruns by what its generation had left.
    std::size_t max_wall_s = 0;
    /// What max_wall_s bounds (see DeadlineMode): the search alone, at a
    /// generation boundary, by default; the whole run under Finish.
    DeadlineMode deadline_mode = DeadlineMode::Generation;
    /// Under `deadline_mode = "finish"`, the seconds before max_wall_s at
    /// which the search is cancelled, left for the end of the run. Zero sizes
    /// it from max_wall_s (RunDeadline::reserve_s).
    std::size_t end_reserve_s = 0;
    std::size_t population_size = 200;
    /// Which budget ends the search (see TerminationMode).
    TerminationMode termination = TerminationMode::Generations;
    SelectionScheme selection_scheme = SelectionScheme::Nsga2Apportion;
    /// Under NSGA-II on the FRETISH path, move a realizable candidate one front
    /// down when a rule proves another realizable candidate in the pool
    /// strictly stronger (see "Maximality demotion" in docs/dev/algorithm.md).
    bool maximality_demotion = false;
    /// Under NSGA-II on the FRETISH path, how a front is spread (see
    /// Crowding). Objective by default. Draws nothing either way.
    Crowding crowding = Crowding::Objective;
    /// Under NSGA-II on the FRETISH path, rank by one more objective: minus
    /// the number of accumulated repairs that rule-imply a realizable
    /// candidate, and 0 for an unrealizable one (see "Diversity mechanisms" in
    /// docs/dev/algorithm.md). Off by default. Draws nothing.
    bool novelty = false;
    /// Under NSGA-II on the FRETISH path, order each front by the novelty
    /// count first (fewer accumulated repairs rule-implying a realizable
    /// candidate ranks better), then by crowding (see "Diversity mechanisms" in
    /// docs/dev/algorithm.md). Ranking across fronts is unchanged. Off by
    /// default; refused together with novelty. Draws nothing.
    bool novelty_tiebreak = false;
    /// FRETISH only: seed the search with the original plus one-step
    /// weakenings spread round-robin over the guarantees its MRS walk refused
    /// and its weakenable assumptions, in place of population_size copies of
    /// the original. Off by default; off, it draws nothing.
    bool spread_init = false;
    /// With maximality_demotion on, remove a flagged candidate from the
    /// survivor pool instead of moving it one front down. The candidate proved
    /// stronger stays, so the pool cannot empty. The parent ordering still
    /// demotes (see "Maximality demotion" in docs/dev/algorithm.md). Requires
    /// maximality_demotion.
    bool maximality_removal = false;
    double selection_rate = 0.5;
    /// The top elitism_rate fraction of the population carries over into the
    /// next generation verbatim, bypassing crossover, mutation and the
    /// offspring filters. Must be strictly less than selection_rate, as the
    /// elites are a subset of the selected parents. The output gate still
    /// screens what elites carry in.
    double elitism_rate = 0.1;
    double crossover_rate = 0.1;
    /// FRETISH only: of the crossovers on an offspring mutation left unchanged
    /// whose two parents both carry a realizability verdict, the fraction that
    /// take the order crossover (include/genetic/order_crossover.hpp) in place
    /// of the subformula graft: a join of two realizable parents, a meet of two
    /// unrealizable ones, and path relinking between one of each. Read before
    /// the RandomSource is drawn, so at 0 the search draws as it did before the
    /// arm existed.
    double p_order_crossover = 0.0;
    double mutation_rate = 1.0;
};
