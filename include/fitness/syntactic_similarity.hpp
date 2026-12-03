#pragma once

/// @file syntactic_similarity.hpp
/// @brief Syntactic similarity between requirements and specifications by
///        comparing shared sub-formula structure.

#include <cstddef>

#include "requirement.hpp"

/// Computes syntactic similarity between two requirements as the equally
/// weighted mean of five components: the formula-level similarity of the two
/// triggers, that of the two responses, and one each for the timing, the scope
/// and the condition type.
///
/// The timing, scope and condition-type components compare the keywords as
/// tokens (timing_token_similarity and its siblings), so this score rests on
/// syntax alone. The order measures that read meaning into a keyword are
/// scored in the semantic objective (see keyword_order_similarity).
///
/// @param requirement       The first requirement to compare
/// @param other_requirement The second requirement to compare
/// @return                  A syntactic similarity score in the range [0, 1]
double syntactic_similarity(const Requirement& requirement,
                            const Requirement& other_requirement);

/// Computes syntactic similarity between two specifications as the slot-wise
/// mean of Eq. 8 of the paper. Assumptions pair with assumptions and guarantees
/// with guarantees, by index, because slot i of a candidate descends from slot
/// i of the original; each slot of either side counts once. A paired slot
/// scores the requirement-level @ref syntactic_similarity. A requirement
/// present on one side only, or tombstoned on one side only, scores 0, so a
/// candidate that gained an assumption or tombstoned a guarantee scores below 1
/// even where every paired requirement agrees. A slot tombstoned on both sides
/// scores 1.
///
/// Both specifications must have at least one requirement; this is asserted,
/// so it goes unchecked under NDEBUG.
///
/// @param specification       The first specification to compare (non-empty)
/// @param other_specification The second specification to compare (non-empty)
/// @return                    A syntactic similarity score in the range [0, 1]
double syntactic_similarity(const Specification& specification,
                            const Specification& other_specification);

/// The timing term of the order-based keyword measure: the Jaccard overlap of
/// the two timings' downward closures in the timing implication order, under a
/// geometric weighting of the tick families. A stop timing sits outside the
/// order and scores by its kind and stop formula.
/// @return A similarity in [0, 1]
double timing_order_similarity(const Timing& tim, const Timing& tim_other);

/// The scope term of the order-based keyword measure: the Jaccard overlap of
/// the timepoint regions the two scopes enforce over, averaged with whether
/// they name the same mode. It is deliberately not the implication order the
/// `p_scope` mutation arm walks: that order depends on the timing as well as
/// the scope, and a similarity between two scopes has to be a property of the
/// scopes alone.
/// @return A similarity in [0, 1]
double scope_order_similarity(const Scope& lhs, const Scope& rhs);

/// The condition-type term of the order-based keyword measure: Jaccard on
/// downsets of the order in which Continual implies Trigger, so 1 for an equal
/// pair and 1/2 otherwise.
/// @return 1.0 or 0.5
double condition_type_order_similarity(ConditionType lhs, ConditionType rhs);

/// The mean of timing_order_similarity, scope_order_similarity and
/// condition_type_order_similarity over a requirement pair. The keyword side of
/// the semantic term (see semantic_pair_similarity).
/// @return A similarity in [0, 1]
double keyword_order_similarity(const Requirement& requirement,
                                const Requirement& other_requirement);

/// The timing term of the syntactic score, by syntax alone. Two
/// timings with no argument score 1 if they are the same keyword and 0
/// otherwise. Otherwise the score is the mean of the keyword match and the
/// argument match: two tick counts match when equal, two stops by their
/// formulas' syntactic similarity, and anything else not at all. So `within 5`
/// against `after 5` or `within 6` scores 1/2, and against `always` 0.
/// @return A similarity in [0, 1]
double timing_token_similarity(const Timing& tim, const Timing& tim_other);

/// The scope term of the syntactic score: the mean of whether the two scope
/// kinds are equal and whether the two modes are.
/// @return 0, 0.5 or 1
double scope_token_similarity(const Scope& lhs, const Scope& rhs);

/// The condition-type term of the syntactic score: 1 if equal, else 0.
/// @return 0 or 1
double condition_type_token_similarity(ConditionType lhs, ConditionType rhs);
