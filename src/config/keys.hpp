#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "config.hpp"

// What the parser demands of a key's value.
enum class KeyCheck : std::uint8_t {
    None,
    Probability,  // in [0, 1]
    NonNegative,  // >= 0
    Positive,     // > 0, which for an integer is >= 1
};

// Which repair paths read a key. A run warns about a key that its path does
// not read when it is set away from its default, and records it as null.
// Both is every path. Ordered is FRETISH and PSP: the order-directed
// breeding mechanisms, which TLSF's OrderedLanguage does not provide.
enum class KeyReader : std::uint8_t { Both, Fretish, Tlsf, Psp, Ordered };

// One field of Config, reached through its section struct. A pointer to
// member cannot name a field of a member, so a key holds the two accessors
// instead. Two Fields are equal when they reach the same field.
template <typename T>
struct ConfigField {
    using value_type = T;
    T& (*ref)(Config&);
    const T& (*cref)(const Config&);

    friend constexpr bool operator==(ConfigField lhs, ConfigField rhs) {
        return lhs.ref == rhs.ref;
    }
};

namespace config_detail {

// `obj.*First.*Rest...`, as an lvalue of the right constness.
template <auto First, auto... Rest, typename Object>
constexpr auto& follow(Object& obj) {
    auto& next = obj.*First;
    if constexpr (sizeof...(Rest) == 0) {
        return next;
    } else {
        return follow<Rest...>(next);
    }
}

template <auto... Path>
struct Accessor {
    using Value = std::remove_reference_t<decltype(follow<Path...>(
        std::declval<Config&>()))>;
    static Value& ref(Config& cfg) { return follow<Path...>(cfg); }
    static const Value& cref(const Config& cfg) { return follow<Path...>(cfg); }
};

}  // namespace config_detail

// The field at `cfg.*Path...`, as in
// config_field<&Config::mutation, &MutationConfig::p_monotone>().
template <auto... Path>
constexpr auto config_field() {
    using Access = config_detail::Accessor<Path...>;
    return ConfigField<typename Access::Value>{&Access::ref, &Access::cref};
}

using ConfigMember =
    std::variant<ConfigField<double>, ConfigField<std::size_t>,
                 ConfigField<bool>, ConfigField<std::chrono::milliseconds>,
                 ConfigField<SelectionScheme>, ConfigField<TerminationMode>,
                 ConfigField<DeadlineMode>, ConfigField<StatusGrading>,
                 ConfigField<MrsAdmissionOrder>, ConfigField<StatusTiebreak>,
                 ConfigField<GateRealizable>, ConfigField<Crowding>,
                 ConfigField<RealizabilityBackend>,
                 ConfigField<ImplicationOrder>, ConfigField<TraceCounter>>;

struct ConfigKey {
    const char* section = nullptr;  // dotted, as in "tlsf.mutation"
    const char* key = nullptr;
    ConfigMember member;
    KeyCheck check = KeyCheck::None;
    KeyReader reader = KeyReader::Both;
    const char* description = nullptr;  // for schemas/config-schema.json
    // The comment lines above it in example-config.toml.
    const char* note = nullptr;
};

// Every TOML key, which the parser reads (src/config_io.cpp), declares to its
// unknown-key warning, and writes back into run.json (src/repair/manifest.cpp).
// schemas/config-schema.json and example-config.toml are generated from it
// (src/config/reference.cpp). Listed in read order, which decides the error
// reported for a config with more than one.
inline constexpr std::array<ConfigKey, 83> k_config_keys{{
    {"genetic", "generations",
     config_field<&Config::genetic, &GeneticConfig::generations>(),
     KeyCheck::Positive, KeyReader::Both, "Number of evolution rounds.", ""},
    {"genetic", "population_size",
     config_field<&Config::genetic, &GeneticConfig::population_size>(),
     KeyCheck::Positive, KeyReader::Both, "Candidates per generation.", ""},
    {"genetic", "selection_rate",
     config_field<&Config::genetic, &GeneticConfig::selection_rate>(),
     KeyCheck::Probability, KeyReader::Both,
     "Fraction of population selected as parents each generation.", ""},
    {"genetic", "elitism_rate",
     config_field<&Config::genetic, &GeneticConfig::elitism_rate>(),
     KeyCheck::Probability, KeyReader::Both,
     "Fraction of the population carried over verbatim each generation, "
     "bypassing crossover, mutation, and filters. Must be less than "
     "selection_rate. Redundant on paper under either NSGA-II scheme, whose "
     "(mu+lambda) survivor step is already elitist, and kept at 0.1 for wall "
     "time alone: the only measured difference is that 0 costs 4.0% more, "
     "yield and quality being level.",
     "elites are a subset of the parents, so this must stay < selection_rate.\n"
     "Redundant on paper under NSGA-II, and kept at 0.1 for wall time\n"
     "alone: the 2026-08-23 monotone campaign puts 0 at 4.0% more wall\n"
     "time and level on yield and quality -- see docs/configuration.rst.\n"},
    {"genetic", "crossover_rate",
     config_field<&Config::genetic, &GeneticConfig::crossover_rate>(),
     KeyCheck::Probability, KeyReader::Both,
     "Probability of crossover between parents.", ""},
    {"genetic", "p_order_crossover",
     config_field<&Config::genetic, &GeneticConfig::p_order_crossover>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "FRETISH only: of the crossovers on an offspring mutation left "
     "unchanged whose parents both carry a realizability verdict, the fraction "
     "that take the order crossover: a "
     "join of two realizable parents, a meet of two unrealizable ones, or path "
     "relinking between one of each. 0 draws nothing.",
     "FRETISH only: the share of crossovers of an unmutated offspring\n"
     "between parents with known realizability that join, meet or relink them "
     "along the implication "
     "order\n"
     "instead of grafting subformulae. 0 draws nothing.\n"},
    {"genetic", "mutation_rate",
     config_field<&Config::genetic, &GeneticConfig::mutation_rate>(),
     KeyCheck::Probability, KeyReader::Both,
     "Probability of mutating an offspring.",
     "per offspring, unlike the per-requirement rates in [mutation]\n"},
    {"genetic", "max_individuals",
     config_field<&Config::genetic, &GeneticConfig::max_individuals>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Offspring budget for the whole run under termination = 'individuals'; "
     "ignored under 'generations'. An offspring counts only when it differs "
     "from the parent it was bred from, matching what AuRUS counts. Zero is "
     "rejected under 'individuals' rather than meaning unlimited.",
     "Offspring budget under termination = \"individuals\"; ignored otherwise, "
     "and\n"
     "rejected at 0 there rather than read as unlimited.\n"},
    {"genetic", "max_wall_s",
     config_field<&Config::genetic, &GeneticConfig::max_wall_s>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Wall-clock deadline for the whole run in seconds; 0 is no deadline. "
     "Independent of termination and honoured under both. The search stops at "
     "the first generation boundary or bred offspring past the deadline and "
     "then writes its output normally, which is why this beats the harness's "
     "external kill: a killed run leaves no run.json and is censored with "
     "nothing recorded, where a run that stops itself reports what it found "
     "and which budget ended it. Measured from the same origin as the "
     "manifest's wall_s. Filters, scoring and the final realizability gate are "
     "not interrupted, so a run overruns by whatever the generation it was in "
     "had left.",
     "Wall-clock deadline for the whole run in seconds, 0 for none. Honoured "
     "under\n"
     "both termination modes. A run that stops on its own deadline still "
     "writes\n"
     "run.json and its repairs, where one killed by the harness writes "
     "neither.\n"},
    {"genetic", "deadline_mode",
     config_field<&Config::genetic, &GeneticConfig::deadline_mode>(),
     KeyCheck::None, KeyReader::Both,
     "What max_wall_s bounds. 'generation' (default) stops the search at the "
     "first generation boundary past it and interrupts nothing, so a run "
     "overruns by what its generation and the end of the run had left. "
     "'finish' ends the run by max_wall_s: the search is cancelled "
     "end_reserve_s before it, killing the solver calls in flight and "
     "discarding the unfinished generation, and the implication checks and "
     "climb steps still pending shortly before max_wall_s answer without a "
     "solver call (not implied, refused), so every repair written passed the "
     "output gate. A run that ends before the cancellation is the run "
     "'generation' gives. Requires max_wall_s > 0.",
     "What max_wall_s bounds: \"generation\" stops the search at a generation\n"
     "boundary past it; \"finish\" cancels the search end_reserve_s before it "
     "and\n"
     "ends the run by it.\n"},
    {"genetic", "end_reserve_s",
     config_field<&Config::genetic, &GeneticConfig::end_reserve_s>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Under deadline_mode = 'finish', the seconds before max_wall_s at which "
     "the search is cancelled, left for the end of the run: the output gate, "
     "the implication filter's pending checks and the climb. 0 sizes it as a "
     "twentieth of max_wall_s, held between 30 and 600 seconds; it is never "
     "more than half of max_wall_s. Ignored under 'generation'.",
     "Seconds before max_wall_s at which deadline_mode = \"finish\" cancels "
     "the\n"
     "search; 0 is a twentieth of max_wall_s, between 30 and 600.\n"},
    {"genetic", "termination",
     config_field<&Config::genetic, &GeneticConfig::termination>(),
     KeyCheck::None, KeyReader::Both,
     "Which budget ends the search. 'generations' is PEREDUR's own: the "
     "[genetic] generations rounds, whatever they cost. 'individuals' is "
     "AuRUS's, for a head-to-head where both tools get the same number of "
     "offspring rather than the same wall clock -- its GA stops once "
     "numberOfVisitedIndividuals reaches GA_MAX_NUM_INDIVIDUALS, counted per "
     "offspring admitted to the new population and checked between offspring "
     "rather than at a generation boundary. generations still bounds the run "
     "under 'individuals', as GA_GENERATIONS does for AuRUS, and max_wall_s is "
     "honoured under both. Requires max_individuals >= 1.",
     "What ends the search. \"generations\" is PEREDUR's own budget: the "
     "rounds above,\n"
     "whatever they cost. \"individuals\" is AuRUS's, for a head-to-head where "
     "both\n"
     "tools get the same number of offspring rather than the same wall clock; "
     "it\n"
     "stops once max_individuals offspring have been bred, counted per "
     "offspring\n"
     "that differs from its parent and checked between offspring rather than "
     "at a\n"
     "generation boundary. generations still bounds the run under either.\n"},
    {"genetic", "selection_scheme",
     config_field<&Config::genetic, &GeneticConfig::selection_scheme>(),
     KeyCheck::None, KeyReader::Both,
     "Selection scheme: 'nsga2-apportion' (default) ranks the (mu + lambda) "
     "pool by Pareto non-domination and crowding distance over the individual "
     "fitness components, deduplicating the pool first and apportioning the "
     "population_size slots over the distinct survivors by 1 / (1 + rank) "
     "under the largest-remainder (Hamilton) method; 'weighted' ranks by the "
     "weighted-average fitness scalar, but converges prematurely and is "
     "retained for comparison; 'random' orders the parents and keeps the "
     "(mu + lambda) survivors by a uniform shuffle that reads no objective, "
     "the undirected baseline for an evaluation. Spelled 'nsga2' and "
     "'nsga2-replicate' before "
     "2026-08-06, and 'nsga2-truncate' was removed on 2026-10-30; those values "
     "are rejected, so reproduce an archived campaign at the commit its "
     "PROVENANCE.json names.",
     "\"nsga2-apportion\" | \"weighted\" | \"random\". Under NSGA-II\n"
     "the [fitness] weights only select which components are active (weight > "
     "0);\n"
     "they no longer bias selection, and the (mu+lambda) survivor pooling is "
     "already\n"
     "elitist, so elitism_rate = 0 is the natural companion on paper -- though "
     "it\n"
     "measured slower in both campaigns that tested it, which is why the "
     "default\n"
     "stays at 0.1.\n"
     "\"nsga2-truncate\", the default until 2026-08-14, was removed on "
     "2026-10-30.\n"},
    {"genetic", "maximality_demotion",
     config_field<&Config::genetic, &GeneticConfig::maximality_demotion>(),
     KeyCheck::None, KeyReader::Both,
     "Under nsga2-apportion, move a realizable candidate of the (mu + lambda) "
     "pool one front down when another realizable candidate is proved "
     "strictly stronger than it, slot by slot and by rule alone. A weaker "
     "timing or a removed guarantee costs nothing on similarity, so without "
     "this a gutted repair can sit on the first front beside the one it "
     "weakens. On TLSF it also counts the final front's gutted members in "
     "run.json, which FRETISH and PSP count on every run.",
     "Under nsga2-apportion: demote a realizable candidate one front\n"
     "when another realizable one is proved strictly stronger.\n"},
    {"genetic", "crowding",
     config_field<&Config::genetic, &GeneticConfig::crowding>(), KeyCheck::None,
     KeyReader::Fretish,
     "Under nsga2-apportion, how the members of one front are spread. "
     "\"objective\" is the crowding distance in objective space. "
     "\"specification\" orders each front by greedy farthest-point selection "
     "under the share of assumption and guarantee slots whose requirements "
     "differ, seeded with the members of every better front, so the last "
     "front is filled with the members least like those already kept. "
     "FRETISH only; draws nothing.",
     "FRETISH only, under nsga2-apportion: \"objective\" crowding distance, "
     "or\n"
     "\"specification\" (farthest-point by slot Hamming distance). "
     "\"objective\" by default.\n"},
    {"genetic", "novelty",
     config_field<&Config::genetic, &GeneticConfig::novelty>(), KeyCheck::None,
     KeyReader::Both,
     "Under nsga2-apportion, rank by one more minimised objective: the number "
     "of repairs accumulated so far that the implication rule proves imply a "
     "realizable candidate, so a repair below one already found ranks lower. "
     "An unrealizable candidate scores 0, since no realizable repair implies "
     "it. Rule implication only, cached per candidate; launches no process "
     "and draws nothing.",
     "Under nsga2-apportion: minimise the number of accumulated repairs\n"
     "that rule-imply a realizable candidate. Off by default.\n"},
    {"genetic", "novelty_tiebreak",
     config_field<&Config::genetic, &GeneticConfig::novelty_tiebreak>(),
     KeyCheck::None, KeyReader::Both,
     "Under nsga2-apportion, order the members of each non-domination front "
     "by the novelty count first (fewer accumulated repairs that the "
     "implication rule proves imply a realizable candidate ranks better) and "
     "by crowding second. Ranking across fronts and the objectives are "
     "unchanged. Cannot be combined with genetic.novelty. Draws nothing.",
     "Under nsga2-apportion: order each front by the novelty count,\n"
     "then by crowding. Not with novelty. Off by default.\n"},
    {"genetic", "spread_init",
     config_field<&Config::genetic, &GeneticConfig::spread_init>(),
     KeyCheck::None, KeyReader::Fretish,
     "Seed the first generation with the original plus one-step weakenings "
     "of it, spread round-robin over the guarantees the original's MRS walk "
     "refused (every live weakenable guarantee where it refused none) and its "
     "weakenable assumptions, each scored like any candidate, in place of "
     "population_size copies of the original. A slot whose weakening is not "
     "proved by rule after a few draws keeps the original. FRETISH only.",
     "FRETISH only: seed the population with one-step weakenings of the "
     "original\n"
     "spread over its refused guarantees and its assumptions. Off by "
     "default.\n"},
    {"genetic", "maximality_removal",
     config_field<&Config::genetic, &GeneticConfig::maximality_removal>(),
     KeyCheck::None, KeyReader::Both,
     "With maximality_demotion on, remove a candidate the rule flags from the "
     "(mu + lambda) pool at survivor selection instead of moving it one front "
     "down, so a gutted repair keeps no slot even when the pool is smaller "
     "than population_size. The candidate proved stronger stays. The parent "
     "ordering still demotes. Requires maximality_demotion.",
     "With maximality_demotion: remove the flagged candidate at survivor "
     "selection\n"
     "instead of demoting it. Requires maximality_demotion.\n"},
    {"fitness", "weight_syntactic",
     config_field<&Config::fitness, &FitnessConfig::weight_syntactic>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Syntactic similarity component weight. The defaults match AuRUS's "
     "Settings.java: 0.1 syntactic, 0.2 semantic (its lost and won models at "
     "0.1 each) and 0.7 status.",
     "AuRUS's weights (Settings.java): its lost- and won-model terms, 0.1 "
     "each, are\n"
     "the one semantic term here.\n"},
    {"fitness", "weight_semantic",
     config_field<&Config::fitness, &FitnessConfig::weight_semantic>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Semantic similarity (model counting) component weight.", ""},
    {"fitness", "weight_status",
     config_field<&Config::fitness, &FitnessConfig::weight_status>(),
     KeyCheck::NonNegative, KeyReader::Both, "Realizability status weight.",
     ""},
    {"fitness", "status_grading",
     config_field<&Config::fitness, &FitnessConfig::status_grading>(),
     KeyCheck::None, KeyReader::Both,
     "How the status objective grades below realizability: 'mrs' (default) "
     "scores 0 for an unsatisfiable component or specification, and otherwise "
     "the greedy maximal-realizable-subset fraction, admitting guarantee-side "
     "parts in the order mrs_admission_order sets and scoring the fraction "
     "kept. The three-point 'tiered' scale was removed on 2026-10-30, after "
     "the 2026-08-11 campaign measured mrs at 410/480 repairs against its "
     "367/480. 'aurus' is AuRUS's own six-level ladder (0, 0.05, 0.1, 0.2, "
     "0.5, 1.0), graded by which side of the specification is satisfiable on "
     "its own; it is the only scale that does not fold well-separation into "
     "its realizability query, because AuRUS never asks that question, and it "
     "exists for an ablation against the design peredur derives from.",
     "\"mrs\" grades the unrealizable region by the fraction of guarantee-side "
     "parts a\n"
     "greedy sweep keeps realizable.\n"
     "\"aurus\" is AuRUS's own ladder, graded by which side is satisfiable "
     "alone, and\n"
     "is the one scale that does not penalise a candidate realizable only by\n"
     "defeating its own assumptions -- it is there to be ablated against, not "
     "used.\n"
     "or \"aurus\"\n"},
    {"fitness", "mrs_admission_order",
     config_field<&Config::fitness, &FitnessConfig::mrs_admission_order>(),
     KeyCheck::None, KeyReader::Both,
     "Which order the MRS walk admits guarantee-side parts in, read only under "
     "status_grading = 'mrs'. 'spec' is the specification's own index order. "
     "'degree' (default) admits parts by ascending pairwise-conflict degree, "
     "so a part that cannot be held with most of the others is deferred rather "
     "than blocking them; it costs n(n-1)/2 + n subset queries once, before "
     "the search starts. Both are constant across a run, which is what the "
     "walk needs for seed reproducibility and for RealizabilityChecker's "
     "cache. Measured over populations of mutants across six TLSF "
     "specifications, degree scores 0.587 against spec order's 0.529 at 1.02x "
     "the ltlsynt execs.",
     "Which order that sweep admits parts in. \"degree\" defers the parts "
     "that\n"
     "conflict with most others, costing one pairwise pass over the input "
     "before the\n"
     "search starts; \"spec\" is the specification's own index order.\n"
     "or \"spec\"\n"},
    {"fitness", "status_tiebreak",
     config_field<&Config::fitness, &FitnessConfig::status_tiebreak>(),
     KeyCheck::None, KeyReader::Both,
     "What separates candidates with the same status when nsga2-apportion "
     "ranks them, read only under status_grading = 'mrs'. 'none' (default) "
     "leaves them tied. 'breach' orders them by the chance that random inputs "
     "reach, within five rounds and against the best system, a state in which "
     "the guarantees can no longer be met and the environment still wins; a "
     "lower chance ranks better. Candidates with different statuses keep their "
     "order, and the reported fitness does not change. Draws nothing.",
     "What separates candidates with the same status when NSGA-II ranks them:\n"
     "\"none\", or \"breach\" (how soon random inputs break the "
     "guarantees).\n"},
    {"mutation", "p_trigger",
     config_field<&Config::mutation, &MutationConfig::p_trigger>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "Weight of the trigger in the draw of the one field a FRETISH mutation "
     "rewrites.",
     "Weights of the parts of a FRETISH requirement in the draw of the one "
     "part a\n"
     "mutation rewrites. A part at 0 is never drawn.\n"},
    {"mutation", "p_response",
     config_field<&Config::mutation, &MutationConfig::p_response>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "Weight of the response in the draw of the one field a FRETISH mutation "
     "rewrites.",
     ""},
    {"mutation", "p_timing",
     config_field<&Config::mutation, &MutationConfig::p_timing>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "Weight of the timing in the draw of the one field a FRETISH mutation "
     "rewrites.",
     ""},
    {"mutation", "p_condition_type",
     config_field<&Config::mutation, &MutationConfig::p_condition_type>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "FRETISH only: weight of the condition type in the draw of the one field "
     "a mutation rewrites; the move follows its implication order (Continual "
     "strengthens, Trigger weakens).",
     "FRETISH only, at p_timing's weight. p_scope needs the specification to "
     "declare a\n"
     "mode to have anywhere to go.\n"},
    {"mutation", "p_scope",
     config_field<&Config::mutation, &MutationConfig::p_scope>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "FRETISH only: weight of the scope in the draw of the one field a "
     "mutation rewrites; the move follows its implication order. Needs a "
     "declared mode to reach any non-Global scope.",
     ""},
    {"mutation", "p_stop",
     config_field<&Config::mutation, &MutationConfig::p_stop>(),
     KeyCheck::Probability, KeyReader::Fretish,
     "FRETISH only: weight of the stop condition of an until or before timing "
     "in the draw of the one field a mutation rewrites. A requirement without "
     "one leaves it out of the draw.",
     "FRETISH only: the weight of the stop condition of an `until` or "
     "`before`\n"
     "timing, left out of the draw on a requirement without one.\n"},
    {"mutation", "p_monotone",
     config_field<&Config::mutation, &MutationConfig::p_monotone>(),
     KeyCheck::Probability, KeyReader::Both,
     "Both modes: probability that a rewrite takes the monotone form, whose "
     "result is comparable to what it replaces under implication. On the "
     "FRETISH path it is offered inside the condition and response rewrites; "
     "on the TLSF path it is offered ahead of the temporal and propositional "
     "rewrites. On both, its direction weakens the specification: a "
     "guarantee weakens and an assumption strengthens.",
     "Both modes: the share of rewrites that take the monotone form, moving a\n"
     "formula along the implication order rather than rewriting it freely. On "
     "the\n"
     "FRETISH path it is offered inside the condition and response rewrites, "
     "on the\n"
     "TLSF path ahead of the temporal and propositional ones.\n"},
    {"mutation", "p_add_assumption",
     config_field<&Config::mutation, &MutationConfig::p_add_assumption>(),
     KeyCheck::Probability, KeyReader::Both,
     "Both modes: probability a mutation appends a new environment assumption "
     "(fairness over an input) instead of rewriting an existing "
     "requirement/formula.",
     "Both modes: the probability that a mutation instead appends a new "
     "environment\n"
     "assumption, and the fraction of those guarded by a random input atom "
     "rather\n"
     "than by `true`.\n"},
    {"mutation", "p_remove_guarantee",
     config_field<&Config::mutation, &MutationConfig::p_remove_guarantee>(),
     KeyCheck::Probability, KeyReader::Both,
     "Both modes: probability a mutation deletes one guarantee instead of "
     "rewriting a requirement/formula. The mirror of p_add_assumption; never "
     "removes the last live guarantee. Set to 0 to reproduce a run from before "
     "the operator existed.",
     "The mirror action: delete a guarantee outright, never the last live "
     "one.\n"
     "Some repairs are unreachable without it. Set to 0 to reproduce a run "
     "from\n"
     "before the operator existed.\n"},
    {"mutation", "p_conditional_assumption",
     config_field<&Config::mutation,
                  &MutationConfig::p_conditional_assumption>(),
     KeyCheck::Probability, KeyReader::Both,
     "Of the appended assumptions, the fraction guarded by a random input atom "
     "rather than by 'true'.",
     ""},
    {"mutation", "blame_targeted_slots",
     config_field<&Config::mutation, &MutationConfig::blame_targeted_slots>(),
     KeyCheck::None, KeyReader::Ordered,
     "Draw a rewrite's slot from where the parent's status points. An "
     "unrealizable parent draws from the guarantees its MRS walk refused plus "
     "every assumption, a realizable one from the slots that differ from the "
     "original; on TLSF only the drawn side's list is narrowed. An empty list "
     "or a crossover offspring keeps every live weakenable slot. Costs no "
     "draw.",
     "Aim a rewrite at the guarantees the parent's MRS walk refused (and the\n"
     "assumptions) when the parent is unrealizable, or at the slots that "
     "differ\n"
     "from the original when it is realizable. On by default.\n"},
    {"mutation", "blame_realizable",
     config_field<&Config::mutation, &MutationConfig::blame_realizable>(),
     KeyCheck::None, KeyReader::Ordered,
     "Under blame_targeted_slots: whether a realizable parent's slot is drawn "
     "from the slots that differ from the original. False "
     "leaves a realizable parent every live weakenable slot, while an "
     "unrealizable parent is still narrowed. Costs no draw.",
     "Under blame_targeted_slots: narrow a realizable parent's rewrite to the\n"
     "slots that differ from the original. Set to false to narrow only "
     "an\n"
     "unrealizable parent. On by default.\n"},
    {"mutation", "direction_gated",
     config_field<&Config::mutation, &MutationConfig::direction_gated>(),
     KeyCheck::None, KeyReader::Ordered,
     "FRETISH and PSP only: aim a mutation's direction by the parent's status "
     "where "
     "crossover did not fire. An unrealizable parent keeps the weakening "
     "moves; a realizable one skips the added assumption and the removed "
     "guarantee and takes its directed moves from the steps back towards the "
     "original. A free rewrite moving the forbidden way returns the parent.",
     "FRETISH and PSP only: weaken an unrealizable parent and strengthen a "
     "realizable "
     "one\n"
     "towards the original, and return the parent when a free rewrite moves "
     "the\n"
     "forbidden way. Off by default.\n"},
    {"mutation", "gate_realizable",
     config_field<&Config::mutation, &MutationConfig::gate_realizable>(),
     KeyCheck::None, KeyReader::Ordered,
     "FRETISH and PSP only, under direction_gated: how a realizable parent "
     "strengthens. \"towards\" steps back towards the original and rewrites "
     "freely otherwise. \"free\" takes no step towards the original and "
     "rewrites with the directed arms strengthening, so a slot may move above "
     "the original. \"exchange\" takes one step towards the original in a "
     "slot that differs from it and one weakening in a slot still equal to "
     "it, in the same mutation.",
     "FRETISH and PSP only, under direction_gated: how a realizable parent "
     "strengthens:\n"
     "\"towards\" the original, \"free\" in any direction, or "
     "\"exchange\" (one step back\n"
     "and one weakening of an untouched slot). \"exchange\" by default.\n"},
    {"mutation", "slot_coverage",
     config_field<&Config::mutation, &MutationConfig::slot_coverage>(),
     KeyCheck::None, KeyReader::Fretish,
     "FRETISH only: weight the slot a rewrite draws, including within the "
     "blame-targeted list and the exchange gate's weakening, by 1 / (1 + c), "
     "where c counts the repairs accumulated so far whose same slot differs "
     "from the original. Steps towards the original keep their share of the "
     "draw. While every weight is equal the draw is the unweighted one.",
     "FRETISH only: favour slots the accumulated repairs have not edited when "
     "drawing\n"
     "a rewrite's slot. Off by default.\n"},
    {"mutation", "flip_tabu",
     config_field<&Config::mutation, &MutationConfig::flip_tabu>(),
     KeyCheck::None, KeyReader::Fretish,
     "FRETISH only: generations a slot stays tabu for a lineage that has "
     "flipped realizability on it both ways, a weakening to realizable and a "
     "strengthening to unrealizable in either order. Each individual carries "
     "its lineage's flips per slot, filled in as its offspring are scored. A "
     "tabu slot is skipped by the slot draw, which falls back to the full "
     "list when nothing else is left. 0 keeps no lineage.",
     "FRETISH only: generations a slot is tabu for a lineage that flipped "
     "realizability\n"
     "on it both ways. 0 (off) by default.\n"},
    {"mutation", "flip_sideways",
     config_field<&Config::mutation, &MutationConfig::flip_sideways>(),
     KeyCheck::None, KeyReader::Fretish,
     "FRETISH only, under flip_tabu above 0: in place of skipping a flipped "
     "slot, rewrite it with the direction-free moves alone and keep the "
     "result only where the implication rule finds it incomparable with the "
     "parent.",
     "FRETISH only, under flip_tabu: rewrite a flipped slot sideways instead "
     "of\n"
     "skipping it. Off by default.\n"},
    {"mutation", "step_scaling",
     config_field<&Config::mutation, &MutationConfig::step_scaling>(),
     KeyCheck::Probability, KeyReader::Ordered,
     "FRETISH and PSP only: how far the parent's status scales the choice "
     "between a "
     "large move and a single edge. Each large move's probability (removing a "
     "guarantee, moving a timing off Always or Eventually, a tick-count jump) "
     "is multiplied by 1 + step_scaling * (1 - 2 * status). A crossover "
     "offspring is unscaled. Draws nothing at 0.",
     "FRETISH and PSP only: take more large moves from a parent far from "
     "realizable "
     "and\n"
     "fewer from one near it, scaled by the parent's status. Off (0) by "
     "default.\n"},
    {"mutation", "bisect_steps",
     config_field<&Config::mutation, &MutationConfig::bisect_steps>(),
     KeyCheck::None, KeyReader::Ordered,
     "FRETISH and PSP only, under direction_gated: a realizable parent's "
     "timing step "
     "on a within or for chain moves to the chain's midpoint rather than to "
     "the original's value. Costs no draw.",
     ""},
    {"model_counting", "default_bound",
     config_field<&Config::model_counting,
                  &ModelCountingConfig::default_bound>(),
     KeyCheck::Positive, KeyReader::Both,
     "Trace-length bound k for bounded model counting.", ""},
    {"filters", "run_implication",
     config_field<&Config::filters, &FilterConfig::run_implication>(),
     KeyCheck::None, KeyReader::Both,
     "Enable final implication maximality filter.", ""},
    {"filters", "implication_order",
     config_field<&Config::filters, &FilterConfig::implication_order>(),
     KeyCheck::None, KeyReader::Both,
     "What one specification implying another means for the final "
     "implication filter. 'pair' (default) asks the two sides apart: the "
     "destination's assumptions imply the source's, and the source's "
     "guarantees imply the destination's. 'implication' asks one query over "
     "the two whole lowerings, (A -> G) -> (A' -> G'). Pair is a sub-order "
     "of implication, so it keeps at least as many repairs. On TLSF pair "
     "compares the six sections one by one, assumption sections backwards. "
     "Draws no random number.",
     "\"pair\": S implies S' when A' implies A and G implies G', asked apart.\n"
     "\"implication\": one query, (A -> G) -> (A' -> G'). Pair keeps at least "
     "as\n"
     "many repairs. Pair has been the default since 2026-12-04.\n"},
    {"filters", "assumption_vacuity",
     config_field<&Config::filters, &FilterConfig::assumption_vacuity>(),
     KeyCheck::None, KeyReader::Both,
     "Drop each candidate with a guarantee that holds on every trace its own "
     "assumptions admit (A & !g unsatisfiable), per generation and at the "
     "output gate. Such a guarantee constrains nothing the assumptions do not "
     "already fix: an added assumption that empties its trigger, or a "
     "rewrite the assumptions make true. The vacuity check tests !g alone. "
     "Launches no query for a candidate without live assumptions.",
     "Drop candidates whose guarantee the assumptions alone make true. On by\n"
     "default.\n"},
    {"filters", "climb_output",
     config_field<&Config::filters, &FilterConfig::climb_output>(),
     KeyCheck::None, KeyReader::Both,
     "Strengthen each repair that passes the output gate towards the "
     "original before deduplication and the implication filter. A step is a "
     "one-field move towards the original that is proved a strengthening by "
     "rule, a restored guarantee or a dropped appended assumption, and it is "
     "kept only where the result passes the output gate again. The climb "
     "stops when no step is kept, and draws no random number.",
     "The lattice climb at the output: each gated repair is strengthened "
     "towards\n"
     "the original one proved step at a time, while it stays a repair.\n"},
    {"filters", "climb_orders",
     config_field<&Config::filters, &FilterConfig::climb_orders>(),
     KeyCheck::Positive, KeyReader::Both,
     "Climbs per repair under climb_output. The first tries its steps in slot "
     "order and each later one under a fixed pseudo-random step priority of "
     "its own; every distinct result goes on to the final filters. Draws no "
     "random number. Read only when climb_output is true.",
     ""},
    {"filters", "climb_formula_sites",
     config_field<&Config::filters, &FilterConfig::climb_formula_sites>(),
     KeyCheck::None, KeyReader::Both,
     "Under climb_output, a round in which no step passes goes on to finer "
     "steps on the formula fields (FRETISH condition and response, PSP P to "
     "Z, TLSF section formulae): at each subformula where the field differs "
     "from "
     "the original's, the subformula reverted or combined with the "
     "original's, and the field combined with each top-level operand of the "
     "original's. Each is proved strictly between the field and its "
     "whole-field target. Draws no random number. Read only when "
     "climb_output is true.",
     ""},
    {"filters", "parent_verdict",
     config_field<&Config::filters, &FilterConfig::parent_verdict>(),
     KeyCheck::None, KeyReader::Fretish,
     "FRETISH only: after deduplication, drop each offspring proved stronger "
     "than a parent that an unrealizable query already asked proves "
     "unrealizable. Launches no query.",
     "FRETISH only: drop, before scoring, each offspring proved stronger than "
     "a parent\n"
     "an unrealizable query already asked proves unrealizable. Off by "
     "default.\n"},
    {"runtime", "black_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::black_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Timeout per black SAT query in milliseconds.",
     "Per-call wall-clock budgets in ms; 0 disables one. Ganak takes none:\n"
     "counting is the fitness function's real work, so a slow count is usually "
     "a\n"
     "legitimately hard one rather than a blowup. The rest are bounded because "
     "an\n"
     "unbounded call can stall a whole run.\n"},
    {"runtime", "ltlsynt_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::ltlsynt_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Per-call ltlsynt realizability timeout in milliseconds. Default 10000; 0 "
     "is no timeout. A call exceeding it is killed and reported as undecided, "
     "which does not admit a repair and drops the candidate at the "
     "well-separation filter. It was 500, on the measurement that call "
     "durations are bimodal (95% finish under 50 ms, and a 500 ms cap abandons "
     "within 0.1% of what a 10 s cap does) -- a per-corpus statistic that "
     "hides the per-specification failure: where a specification's own "
     "realizability query exceeds the budget it loses not 0.1% of its calls "
     "but all of them, and even a correct repair is rejected at the final "
     "gate. The startup budget screen warns when the input specification is in "
     "that position.",
     ""},
    {"runtime", "ltlsynt_decompose_budget_ms",
     config_field<&Config::runtime, &RuntimeConfig::ltlsynt_decompose_budget>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "How long, in milliseconds, a realizability query's first ltlsynt "
     "attempt, with SPOT's default decomposition, may run before it is killed "
     "and the query is asked again with --decompose=no in what is left of "
     "ltlsynt_timeout_ms. Default 1000; 0, or a value at or above "
     "ltlsynt_timeout_ms, asks once for the whole budget. Without "
     "decomposition lift's slow queries finish in a fraction of the time, "
     "while some of liquid-mixer's 5 ms queries time out, so neither setting "
     "wins alone.",
     "Milliseconds before a query is re-asked without decomposition.\n"
     "0 asks once.\n"},
    {"runtime", "ltl2tgba_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::ltl2tgba_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Per-call ltl2tgba automaton-construction timeout in milliseconds. "
     "Default 60000; 0 is no timeout. Looser than the ltlsynt budget because a "
     "legitimate determinisation can take tens of seconds. A call exceeding it "
     "scores its requirement pair 0, as unknown, and the individual stays in "
     "the run.",
     ""},
    {"runtime", "trace_counter",
     config_field<&Config::runtime, &RuntimeConfig::trace_counter>(),
     KeyCheck::None, KeyReader::Both,
     "Which engine counts a formula's length-k traces for semantic "
     "similarity. 'dfa' (the default) walks the automaton ltlf2dfa builds. "
     "'unrolled' unrolls the formula over the k positions into a CNF and "
     "counts its models with ganak, which stays small on deep chains of X "
     "where the automaton blows up. 'race' runs both at once, takes the first "
     "answer and kills the other. 'shape' picks 'unrolled' for a formula with "
     "a deep chain of X and 'dfa' otherwise. Every engine gives the same "
     "counts; each is held to ltl2tgba_timeout_ms, and a count no engine "
     "finishes scores its pair 0, as unknown.",
     "'dfa' (ltlf2dfa's automaton), 'unrolled' (a CNF over the k positions,\n"
     "counted by ganak), 'race' (both, the first answer wins) or 'shape'\n"
     "(chosen by the formula's depth of X). Same counts either way.\n"},
    {"runtime", "ltlfilt_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::ltlfilt_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Per-call ltlfilt simplification timeout in milliseconds. Default 10000; "
     "0 is no timeout. An abandoned call returns the formula unsimplified "
     "rather than failing.",
     ""},
    {"runtime", "parallel",
     config_field<&Config::runtime, &RuntimeConfig::parallel>(),
     KeyCheck::Positive, KeyReader::Both,
     "Thread pool size. Omit to use the hardware concurrency, narrowed by the "
     "CPU affinity mask and the cgroup CPU quota.",
     "Thread pool size; the default is the hardware concurrency narrowed by\n"
     "the CPU affinity mask and the cgroup CPU quota, so this key has no "
     "fixed\n"
     "default to pin and stays commented out.\n"},
    {"runtime", "mrs_speculation_depth",
     config_field<&Config::runtime, &RuntimeConfig::mrs_speculation_depth>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "How many steps ahead the MRS walk queries both outcomes of the steps it "
     "has not yet settled, on pool workers that would otherwise sit idle; read "
     "only under status_grading = 'mrs'. 0 turns it off. The walk asks the "
     "same queries in the same order either way, so scores are unchanged; "
     "only wall time and the ltlsynt execs spent on untaken branches move. "
     "Depth d keeps up to 2^(d+1) - 2 queries in flight beside the walk's "
     "own. Values above 8 read as 8.",
     "How many steps ahead the MRS walk queries both outcomes into idle "
     "workers.\n"
     "Scores are unchanged at any value; 0 turns it off.\n"},
    {"runtime", "controller_reuse_min_guarantees",
     config_field<&Config::runtime,
                  &RuntimeConfig::controller_reuse_min_guarantees>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "The fewest guarantees a FRETISH realizability query needs before the "
     "controllers ltlsynt emitted for earlier queries are tried on it ahead of "
     "a new exec; 0 turns the store off. Only a controller's pass is "
     "believed, so the store never makes a verdict wrong; it changes one only "
     "where ltlsynt's own was wrong, as SPOT 2.15.1's decomposition was on "
     "some queries.",
     "Guarantees a query needs before stored controllers are tried on it.\n"
     "0 turns the store off.\n"},
    {"runtime", "controller_reuse_min_screen_ms",
     config_field<&Config::runtime,
                  &RuntimeConfig::controller_reuse_min_screen>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "How long, in milliseconds, the input specification's own realizability "
     "query must take at the startup budget screen for the stored controllers "
     "to be tried; 0 tries them whatever it took. Default 40. A try costs "
     "about 20 ms of controller checks and saves an exec on 30-70% of tries, "
     "so it pays only where execs are slow. The screen took 8-10 ms on the "
     "small FRETISH specifications, where the store cost a quarter of the wall "
     "time, and 441-452 ms on lift, where it halved it. A run with no screen, "
     "as under an unlimited ltlsynt_timeout_ms, keeps the store.",
     "Screened input-query milliseconds below which stored controllers are "
     "not tried.\n"
     "0 always tries them.\n"},
    {"runtime", "mrs_lookahead_kill_grace_ms",
     config_field<&Config::runtime, &RuntimeConfig::mrs_lookahead_kill_grace>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "How long, in milliseconds, a lookahead query of the MRS walk may keep "
     "running once the walk has settled its branch the other way, before its "
     "exec is killed; 0 kills at once. Read only when mrs_speculation_depth "
     "is above 0. A killed query records no verdict.",
     "How long an abandoned MRS lookahead query may run before it is "
     "killed.\n"},
    {"runtime", "spot_server",
     config_field<&Config::runtime, &RuntimeConfig::spot_server>(),
     KeyCheck::None, KeyReader::Both,
     "Run ltlsynt, ltlfilt, ltl2tgba and autfilt through spot-forkserver, "
     "which forks one child of the tool's own code per call, in place of an "
     "exec each. Answers are the tools' own; each call skips 4-5 ms of "
     "start-up. On by default since 2026-12-05. Faster calls decide some "
     "queries an exec would time out on, so set it to false to reproduce an "
     "earlier archive where many calls time out. Where the build has no "
     "server, runs as execs, with a warning only when the key is set "
     "explicitly.",
     "Spot tool calls through spot-forkserver instead of an exec each.\n"
     "Same answers, 4-5 ms less start-up a call.\n"},
    {"runtime", "black_server",
     config_field<&Config::runtime, &RuntimeConfig::black_server>(),
     KeyCheck::None, KeyReader::Both,
     "Answer black's satisfiability and model queries through black-server, "
     "a long-lived process per concurrent caller that runs black's own "
     "solver, in place of an exec each. Answers are black's own; each call "
     "skips 10-11 ms of start-up. Faster calls decide some queries an exec "
     "would time out on, so set it to false to reproduce an earlier archive "
     "where many black calls time out. Where the build has no server, runs "
     "black as an exec, with a warning only when the key is set explicitly.",
     "black calls through black-server instead of an exec each.\n"
     "Same answers, 10-11 ms less start-up a call.\n"},
    {"runtime", "realizability_backend",
     config_field<&Config::runtime, &RuntimeConfig::realizability_backend>(),
     KeyCheck::None, KeyReader::Both,
     "Which engine decides realizability queries. 'ltlsynt' sends every "
     "query to ltlsynt. 'symbolic' first tries a symbolic safety "
     "and GR(1) game over BDDs (tools/symgame), which translates each conjunct "
     "alone, and falls back to ltlsynt on any query it declines, times out on "
     "or fails. 'shadow' asks both and ends the run on any query they decide "
     "differently. 'escalate' (the default) asks ltlsynt first and puts a "
     "query it has not decided within symbolic_escalate_after_ms to the "
     "symbolic game, "
     "resuming ltlsynt when the game gives no verdict; it stops escalating "
     "for the rest of the run when the game decides under a quarter of the "
     "first eight.",
     "'ltlsynt', 'symbolic' (a symbolic game first, ltlsynt for what it\n"
     "declines), 'shadow' (both, ending the run if they disagree) or\n"
     "'escalate' (ltlsynt first, the symbolic game for its slow queries).\n"},
    {"runtime", "symbolic_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::symbolic_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Per-call wall-clock budget for the symbolic backend in milliseconds; 0 "
     "is no timeout. A query that overruns it is asked of ltlsynt with "
     "ltlsynt's own budget.",
     ""},
    {"runtime", "symbolic_escalate_after_ms",
     config_field<&Config::runtime, &RuntimeConfig::symbolic_escalate_after>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Escalate backend only: milliseconds ltlsynt's first attempt at a query "
     "runs before the query is put to the symbolic game; 0 turns escalation "
     "off. The attempt's time comes off ltlsynt's own budgets when it "
     "resumes.",
     ""},
    {"runtime", "symbolic_escalate_budget_ms",
     config_field<&Config::runtime, &RuntimeConfig::symbolic_escalate_budget>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Escalate backend only: the symbolic game's budget in milliseconds on an "
     "escalated query, after which ltlsynt resumes; 0 is no timeout.",
     ""},
    {"runtime", "breach_timeout_ms",
     config_field<&Config::runtime, &RuntimeConfig::breach_timeout>(),
     KeyCheck::NonNegative, KeyReader::Both,
     "Per-call wall-clock budget for tools/breach in milliseconds, read only "
     "under fitness.status_tiebreak = 'breach'; 0 is no timeout. A query that "
     "overruns it leaves its candidate last among those it is tied with.",
     ""},
    {"runtime", "max_scoring_failure_rate",
     config_field<&Config::runtime, &RuntimeConfig::max_scoring_failure_rate>(),
     KeyCheck::Probability, KeyReader::Both,
     "Fraction of a generation whose fitness scoring, or whose check in any "
     "one "
     "per-generation filter, may throw before the run aborts. A single failure "
     "per generation is always tolerated. Default "
     "0.15, set while an ltl2tgba timeout still dropped its individual; a "
     "timeout now scores the pair as unknown instead.",
     "0.15, not 0.05: set while an ltl2tgba timeout still dropped its "
     "individual.\n"},
    {"tlsf.mutation", "p_assumption",
     config_field<&Config::tlsf, &TlsfConfig::mutation,
                  &TlsfMutationConfig::p_assumption>(),
     KeyCheck::Probability, KeyReader::Tlsf,
     "Probability of mutating an assumption-side section "
     "(INITIALLY/REQUIRE/ASSUME); the guarantee side (PRESET/ASSERT/GUARANTEE) "
     "takes the complement.",
     ""},
    {"tlsf.mutation", "p_temporal",
     config_field<&Config::tlsf, &TlsfConfig::mutation,
                  &TlsfMutationConfig::p_temporal>(),
     KeyCheck::Probability, KeyReader::Tlsf,
     "Probability that a chosen section formula is rewritten by the "
     "temporal-structure mutation (may insert/drop/swap X/F/G/U/R/W) rather "
     "than the skeleton-preserving propositional rewrite.",
     ""},
    {"tlsf.mutation", "p_clone_assumption",
     config_field<&Config::tlsf, &TlsfConfig::mutation,
                  &TlsfMutationConfig::p_clone_assumption>(),
     KeyCheck::Probability, KeyReader::Tlsf,
     "Of the assumptions p_add_assumption appends, the fraction that copy an "
     "existing live ASSUME conjunct rather than build one from the template; "
     "ordinary mutation then edits the copy. Falls back to the template when "
     "there is nothing live to copy.",
     "Of the assumptions [mutation] p_add_assumption appends, the fraction "
     "that copy\n"
     "an existing one instead of building from the template, which emits at "
     "most\n"
     "seven nodes where the assumption-shaped ideals run to thirty.\n"},
    {"psp", "p_pattern", config_field<&Config::psp, &PspConfig::p_pattern>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of the pattern in the draw of the one field a PSP mutation "
     "rewrites; the move is one covering edge along the pattern order of its "
     "scope's class.",
     "Weights of the fields of a PSP requirement in the draw of the one field "
     "a\n"
     "mutation rewrites. Pattern, scope and count move along their orders; P "
     "to Z\n"
     "are rewritten along their polarity under [mutation] p_monotone. A field "
     "at 0\n"
     "is never drawn.\n"},
    {"psp", "p_scope_kind",
     config_field<&Config::psp, &PspConfig::p_scope_kind>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of the scope in the draw of the one field a PSP mutation "
     "rewrites; the move is one covering edge along the scope order of its "
     "pattern's cell.",
     ""},
    {"psp", "p_count", config_field<&Config::psp, &PspConfig::p_count>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of the count of a bounded PSP pattern in the draw of the one "
     "field a mutation rewrites; the move halves or doubles it, or takes a "
     "donated count. A pattern without one leaves it out of the draw.",
     ""},
    {"psp", "p_p", config_field<&Config::psp, &PspConfig::p_p>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of P in the draw of the one field a PSP mutation rewrites.", ""},
    {"psp", "p_s", config_field<&Config::psp, &PspConfig::p_s>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of S in the draw of the one field a PSP mutation rewrites.", ""},
    {"psp", "p_q", config_field<&Config::psp, &PspConfig::p_q>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of Q, the scope's opening, in the draw of the one field a PSP "
     "mutation rewrites.",
     ""},
    {"psp", "p_r", config_field<&Config::psp, &PspConfig::p_r>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of R, the scope's closing, in the draw of the one field a PSP "
     "mutation rewrites.",
     ""},
    {"psp", "p_t", config_field<&Config::psp, &PspConfig::p_t>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of T, a chain's second element, in the draw of the one field a "
     "PSP mutation rewrites.",
     ""},
    {"psp", "p_z", config_field<&Config::psp, &PspConfig::p_z>(),
     KeyCheck::Probability, KeyReader::Psp,
     "Weight of Z, the constrained chain's forbidden proposition, in the draw "
     "of the one field a PSP mutation rewrites.",
     ""},
}};

// The table names along a dotted section, outermost first.
inline std::vector<std::string_view> section_path(std::string_view dotted) {
    std::vector<std::string_view> names;
    for (;;) {
        const std::size_t dot = dotted.find('.');
        names.push_back(dotted.substr(0, dot));
        if (dot == std::string_view::npos) {
            return names;
        }
        dotted.remove_prefix(dot + 1);
    }
}
