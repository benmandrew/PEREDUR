#pragma once

/// @file fitness.hpp
/// @brief TLSF analogues of the FRETISH fitness components (syntactic,
///        semantic, status) and the factory assembling them into a
///        weighted aggregate over tlsf::Specification.

#include <cstddef>
#include <string>
#include <vector>

#include "config/enums.hpp"
#include "fitness/function.hpp"
#include "fitness/status.hpp"
#include "tlsf/specification.hpp"

struct Config;

/// Positional per-section syntactic similarity of @p spec against @p original.
/// For each of the six sections, formula i of @p spec is paired with formula i
/// of @p original over `min(size)`; a size difference contributes similarity 0
/// for each missing pair. The result is the average of Formula::syntactic
/// similarity over all such pairs across all sections, in [0, 1]. When both
/// specifications hold no formulae the result is 1.0.
double tlsf_syntactic_similarity(const tlsf::Specification& spec,
                                 const tlsf::Specification& original,
                                 const Config& cfg);

/// Realizability status of @p spec on the scale FitnessConfig::status_grading
/// picks from `fitness/status.hpp`. Under StatusGrading::Mrs, the default:
///   0.0 — some section formula, or the whole specification, is unsatisfiable
///   k/n — the greedy walk keeps k of the n guarantee parts realizable
///   1.0 — every part is kept, so the lowering is realizable
///
/// The components are the individual formulae of all six sections. Scoring is
/// delegated to `status_score_mrs`, which the FRETISH path also uses, so the
/// two front ends cannot drift onto different scales again.
///
/// Under StatusGrading::Aurus the scale is instead AuRUS's six-level ladder
/// over the two sides as whole formulae (`assumption_ltl()` against
/// `guarantee_ltl()`, which are its environment and system formulae), through
/// `status_score_aurus`. That branch has no component tier and asks no
/// well-separation query; see the header of `fitness/status.hpp`.
///
/// @p admission_order indexes the parts `tlsf::split_guarantee_parts` returns
/// and is read only under StatusGrading::Mrs; empty means index order. It is
/// projected onto the candidate's own part count, since mutation rewrites a
/// formula into a different number of conjuncts.
/// Before that walk, the conjunction `assumption_ltl() & guarantee_ltl()` is
/// tested for satisfiability once the components pass, and scores 0.0 when it
/// fails.
///
/// @p component_check says whether the score tests its own components; the
/// split scoring path runs each of those queries as a dispatch item of its own
/// and passes ComponentCheck::Skipped so the same query is not asked twice.
///
/// Where @p refused_slots is given, it is filled under StatusGrading::Mrs with
/// the guarantee conjuncts the walk refused a part of, as ascending indices
/// into `tlsf::guarantee_slots(spec)` (tombstones included). It is left empty
/// under StatusGrading::Aurus, and when the walk did not run.
double tlsf_status(const tlsf::Specification& spec, const Config& cfg,
                   const std::vector<std::size_t>& admission_order = {},
                   ComponentCheck component_check = ComponentCheck::Included,
                   std::vector<std::size_t>* refused_slots = nullptr);

/// The components @ref tlsf_status tests individually: the formula of every
/// live entry of all six sections, in section order, with REQUIRE and ASSERT
/// entries under the `G` the lowering gives them. Exposed so a scoring pool
/// can run each one's `black` query concurrently rather than leaving them to
/// the sequential fold inside the score.
std::vector<std::string> tlsf_status_components(
    const tlsf::Specification& spec);

/// Builds the weighted aggregate of the three TLSF fitness components, gated on
/// the same `cfg.fitness.weight_*` fields the FRETISH factory uses. Components
/// with a non-positive weight are omitted.
///
/// The semantic component is positional per section, like
/// @ref tlsf_syntactic_similarity, and takes the mean over every slot of
/// either side (Eq. 8 of the paper). An identical pair scores 1, and a conjunct
/// present or deleted on one side only scores 0. Each other pair contributes
/// the harmonic mean of its two bounded-model-counting containment ratios at
/// bound `cfg.model_counting.default_bound`. A REQUIRE or ASSERT pair counts
/// `G psi` for both entries, as the lowering states them, and the syntactic
/// component compares them the same way. The score is in [0, 1].
AggregateWeightedFitnessFunctionT<tlsf::Specification>
tlsf_get_fitness_function(const tlsf::Specification& original,
                          const Config& cfg);
