#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "fitness/function.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/slot_mean.hpp"
#include "fitness/status.hpp"
#include "runner/black.hpp"
#include "solver_calls.hpp"

// The status objective of make_fitness_function below.
template <typename Spec, typename Scorers>
WeightedFitnessFunctionT<Spec> status_objective(const Spec& original,
                                                const Config& cfg) {
    struct StatusContext {
        Config cfg;
        std::vector<std::size_t> order;
    };
    // Computed here because this is the one place that sees the
    // specification being evolved and is entered once, before anything is
    // scored. Under MrsAdmissionOrder::Spec it costs nothing and stays
    // empty, which the walk reads as index order.
    std::vector<std::size_t> order;
    if (cfg.fitness.status_grading == StatusGrading::Mrs &&
        cfg.fitness.mrs_admission_order == MrsAdmissionOrder::Degree) {
        // The walk's own queries over the original, counted as its scoring.
        const SolverCallScope scope(SolverMechanism::ScoringStatus);
        order = Scorers::admission_order(original);
    }
    const auto status_ctx = std::make_shared<const StatusContext>(
        StatusContext{cfg, std::move(order)});
    auto status = [status_ctx](const Spec& spec) -> double {
        return Scorers::status(spec, status_ctx->cfg, status_ctx->order,
                               ComponentCheck::Included, nullptr);
    };
    auto status_with_refused = [status_ctx](const Spec& spec,
                                            std::vector<std::size_t>& refused) {
        return Scorers::status(spec, status_ctx->cfg, status_ctx->order,
                               ComponentCheck::Included, &refused);
    };
    // One part per component satisfiability query, plus the realizability
    // walk. The walk is handed ComponentCheck::Skipped and the fold applies
    // the component tier from those parts, so no query is asked twice.
    //
    // What that gives up is the walk's short circuit: a candidate with an
    // unsatisfiable component now pays its synthesis queries rather than
    // being graded before they start. The guard cannot be kept without
    // either duplicating every component query or serialising the walk
    // behind them, and the queries it would have saved are the ones
    // RealizabilityChecker memoises most heavily.
    auto split = [status_ctx](const Spec& spec) {
        ObjectiveWork work;
        std::vector<std::string> components = Scorers::status_components(spec);
        const std::size_t n_components = components.size();
        for (std::string& component : components) {
            work.parts.push_back(
                {[formula = std::move(component)] {
                     return global_sat_checker()
                                    .check_satisfiability(formula)
                                    .value_or(false)
                                ? 1.0
                                : k_status_component_unsatisfiable;
                 },
                 k_part_cost_satisfiability});
        }
        // Written by the walk on its worker and read by the fold on the
        // dispatcher, which collects the part's result before folding.
        auto refused = std::make_shared<std::vector<std::size_t>>();
        work.parts.push_back({[status_ctx, &spec, refused] {
                                  return Scorers::status(
                                      spec, status_ctx->cfg, status_ctx->order,
                                      ComponentCheck::Skipped, refused.get());
                              },
                              Scorers::status_walk_cost(spec)});
        const auto component_failed =
            [n_components](const std::vector<double>& values) {
                for (std::size_t i = 0; i < n_components; ++i) {
                    if (values[i] == k_status_component_unsatisfiable) {
                        return true;
                    }
                }
                return false;
            };
        work.combine = [component_failed](const std::vector<double>& values) {
            return component_failed(values) ? k_status_component_unsatisfiable
                                            : values.back();
        };
        // The serial walk never starts behind a failed component, so its
        // refused set is empty there; this one did run, and its set is
        // discarded to match.
        work.refused = [component_failed,
                        refused](const std::vector<double>& values) {
            return component_failed(values) ? std::vector<std::size_t>{}
                                            : *refused;
        };
        return work;
    };
    WeightedFitnessFunctionT<Spec> objective{status, cfg.fitness.weight_status,
                                             "status", split};
    objective.function_with_refused = std::move(status_with_refused);
    return objective;
}

// The fitness factory both front ends build from. What differs between them is
// how a specification is scored, which @p Scorers supplies as static members:
//
//   syntactic(spec, original, cfg)
//   semantic_terms(spec, original, cfg)  SemanticTerms: one counted term per
//                                        changed slot, the rest folded in
//   status(spec, cfg, order, ComponentCheck, refused)
//                                        refused may be null, and a front end
//                                        whose parts name no slot leaves it
//                                        empty
//   status_components(spec)              the component satisfiability queries
//   status_walk_cost(spec)               cost hint for the realizability walk
//   admission_order(original)            conflict_degree_order over its parts
//
// The output gate finds the status objective by its name, "status".
template <typename Spec, typename Scorers>
AggregateWeightedFitnessFunctionT<Spec> make_fitness_function(
    const Spec& original, const Config& cfg) {
    // Held once for the run rather than copied into every part: the original is
    // a whole Specification and Config is large, and a scoring region builds
    // parts for every candidate in the population.
    struct SimilarityContext {
        Spec original;
        Config cfg;
    };
    std::vector<WeightedFitnessFunctionT<Spec>> functions;
    const auto ctx = std::make_shared<const SimilarityContext>(
        SimilarityContext{original, cfg});
    // The similarity objectives are defined by their parts alone; the serial
    // path runs those parts in order and folds them, so it scores exactly what
    // a split scoring region does.
    if (cfg.fitness.weight_syntactic > 0.0) {
        // One part, and the cheapest kind there is: this objective never leaves
        // the process, so splitting its arithmetic across workers would cost
        // more in dispatch than it could save. It is still declared rather than
        // left undecomposed, so the launch order knows it is free.
        auto split = [ctx](const Spec& spec) {
            ObjectiveWork work;
            work.parts.push_back({[ctx, &spec] {
                                      return Scorers::syntactic(
                                          spec, ctx->original, ctx->cfg);
                                  },
                                  k_part_cost_in_process});
            work.combine = [](const std::vector<double>& values) {
                return values.front();
            };
            return work;
        };
        functions.push_back(
            {nullptr, cfg.fitness.weight_syntactic, "syntactic", split});
    }
    if (cfg.fitness.weight_semantic > 0.0) {
        // One part per changed slot, each three bounded model counts over a
        // formula pair independent of every other slot's. The slots that need
        // no count reach the fold as a fixed sum.
        auto split = [ctx](const Spec& spec) {
            ObjectiveWork work;
            SemanticTerms terms =
                Scorers::semantic_terms(spec, ctx->original, ctx->cfg);
            for (std::function<double()>& term : terms.m_counted) {
                work.parts.push_back(
                    {std::move(term), k_part_cost_model_count});
            }
            work.combine =
                [fixed_sum = terms.m_fixed_sum,
                 n_slots = terms.m_n_slots](const std::vector<double>& values) {
                    return slot_mean(fixed_sum, n_slots, values);
                };
            return work;
        };
        functions.push_back(
            {nullptr, cfg.fitness.weight_semantic, "semantic", split});
    }
    if (cfg.fitness.weight_status > 0.0) {
        functions.push_back(status_objective<Spec, Scorers>(original, cfg));
    }
    return AggregateWeightedFitnessFunctionT<Spec>(std::move(functions));
}
