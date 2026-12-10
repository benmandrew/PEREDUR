#pragma once

/// @file semantic_similarity.hpp
/// @brief Semantic similarity between requirements and specifications using
///        bounded model counting of satisfying traces.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "fitness/transfer_matrix.hpp"
#include "requirement.hpp"

struct ModelCountingConfig;

/// The three trace counts a requirement pair yields over a shared atom
/// universe and bound. @c m_conjunction_count counts traces satisfying both
/// requirements; it is at most either individual count at every bound (see
/// count_traces), but only up to floating-point rounding now that @c Count is
/// a float.
struct SemanticSimilarityCounts {
    Count m_requirement_count;
    Count m_other_requirement_count;
    Count m_conjunction_count;
};

/// Counts the length-@p step_count traces of @p ltl over a universe of
/// @p n_total_atoms atoms, memoised on all three arguments.
///
/// The transfer-matrix construction and exponentiation inside count_traces are
/// redone from scratch on every call, even though one side of a comparison is
/// frequently the same formula across an entire population — the original
/// specification's piece, compared against many mutated offspring. Both the
/// FRETISH and TLSF fitness paths count through here so they share one cache.
///
/// Thread-safe: the cache is guarded by an internal mutex.
Count cached_count_traces(const std::string& ltl, std::size_t n_total_atoms,
                          std::size_t step_count);

/// cached_count_traces' hit and miss totals. This cache sits above both
/// ltl2tgba's and ganak's and absorbs the repeats before they reach either, so
/// their hit rates are the residue of this one's and read far lower -- 4.8%
/// for ltl2tgba against 71.8% here, over a 14-specification corpus. Reading
/// either without this one in front of it reads a defect that is not there.
struct CountTracesStats {
    inline static std::size_t n_hits = 0;
    inline static std::size_t n_misses = 0;
};

/// The largest trace length representable for @p n_atoms atoms.
///
/// count_traces sums at most 2^(n_atoms * k) traces, so k is only representable
/// while n_atoms * k stays inside Count's exponent range. Past it the products
/// inside count_traces saturate to infinity, and the assert guarding them is
/// compiled out under NDEBUG — so a release build yields silently wrong counts
/// rather than aborting. Callers must clamp their bound to this.
std::size_t max_representable_step_count(std::size_t n_atoms);

/// Combines the three trace counts into a similarity score in [0, 1]: the
/// harmonic mean of two directional containment terms, each the ratio of the
/// shared count's logarithm to an individual count's (a bound-stable
/// growth-rate comparison, clamped to [0, 1] since rounding can push
/// @c m_conjunction_count a few ulps past an individual count). Exposed for
/// testing; the @c Requirement overloads are the normal entry points.
double semantic_similarity_from_counts(const SemanticSimilarityCounts& counts);

/// Computes the semantic similarity between two requirements using bounded
/// model counting of satisfying traces. The score is the harmonic mean of the
/// two directional log ratios:
///   2 * log shared / (log count(req) + log count(other))   [length-k traces]
/// where shared(req, other, k) is the number of traces of length k satisfying
/// both requirements, and count(req, k) is the number of traces satisfying req.
/// A count of 1 falls back to membership, since log 1 == 0.
/// Returns a value between 0 and 1, where 1 indicates identical trace
/// semantics. Zero counts are boundary cases rather than errors: two
/// unsatisfiable requirements score 1.0, and one unsatisfiable against one
/// satisfiable scores 0.0.
///
/// @param requirement       The first requirement to compare
/// @param other_requirement The second requirement to compare
/// @param step_count        The bound k on trace length for model counting
/// @return                  A semantic similarity score in [0, 1], and 0 when
///                          a count's ltl2tgba construction times out
double semantic_similarity(const Requirement& requirement,
                           const Requirement& other_requirement,
                           std::size_t step_count);

/// The semantic score of one requirement pair as the specification-level score
/// averages it: the mean of the trace-count score and keyword_order_similarity,
/// so the order measures that read meaning into a FRETISH keyword sit in the
/// semantic objective rather than the syntactic one.
///
/// @param requirement        The first requirement to compare
/// @param other_requirement  The second requirement to compare
/// @param step_count         The bound k on trace length for model counting
/// @return                   A semantic similarity score in [0, 1]
double semantic_pair_similarity(const Requirement& requirement,
                                const Requirement& other_requirement,
                                std::size_t step_count);

/// Computes semantic similarity between two specifications as the slot-wise
/// mean of Eq. 8 of the paper. Assumptions pair with assumptions and guarantees
/// with guarantees, by index, and each slot of either side counts once. A slot
/// whose two requirements compare equal scores 1. A slot present on one side
/// only (a surplus requirement) or tombstoned on one side only scores 0. Every
/// other slot scores @ref semantic_pair_similarity. Returns 1.0 when neither
/// side has a slot.
///
/// @param specification       The first specification to compare (non-empty)
/// @param other_specification The second specification to compare (non-empty)
/// @param step_count          The bound k on trace length for model counting
/// @return                    A semantic similarity score in [0, 1]
double semantic_similarity(const Specification& specification,
                           const Specification& other_specification,
                           std::size_t step_count);

/// Overload of specification-level semantic_similarity using the bound from
/// @p cfg.
/// @param specification       The first specification to compare (non-empty)
/// @param other_specification The second specification to compare (non-empty)
/// @param cfg                 Configuration providing the model-counting bound
/// @return                    A semantic similarity score in [0, 1]
double semantic_similarity(const Specification& specification,
                           const Specification& other_specification,
                           const ModelCountingConfig& cfg);

/// One requirement pair that differs between two specifications: slot
/// @c m_slot of the assumptions (@c m_is_guarantee false) or the guarantees.
/// The pointers refer into the two specifications passed to
/// @ref changed_requirement_pairs, which must outlive the pair.
struct ChangedRequirementPair {
    bool m_is_guarantee;
    std::size_t m_slot;
    const Requirement* m_requirement;
    const Requirement* m_other_requirement;
    /// Tombstoned on exactly one side. Such a pair scores 0 without a model
    /// count, as the largest change a slot admits.
    bool m_removed;
};

/// The slots both sides hold whose requirements differ, in the order
/// @ref semantic_similarity_terms counts them: assumptions by index, then
/// guarantees. Identical pairs and surplus slots on either side are left out.
///
/// @param specification       The first specification to compare (non-empty)
/// @param other_specification The second specification to compare (non-empty)
/// @return                    One entry per changed pair
std::vector<ChangedRequirementPair> changed_requirement_pairs(
    const Specification& specification,
    const Specification& other_specification);

/// The specification-level semantic score split for dispatch. @c m_counted
/// holds one callable per slot that needs a model count. @c m_fixed_sum is the
/// summed score of every other slot: 1 for each unchanged slot and 0 for each
/// surplus or one-sided tombstone. @c m_n_slots counts all slots, the
/// denominator of the mean.
struct SemanticTerms {
    std::vector<std::function<double()>> m_counted;
    double m_fixed_sum = 0.0;
    std::size_t m_n_slots = 0;
};

/// The specification-level score in parts: the changed, live pairs of
/// @ref changed_requirement_pairs as callables, in the order the score sums
/// them, and every other slot folded into the fixed sum.
///
/// Each callable is three bounded model counts (a formula, its counterpart, and
/// their conjunction), and the pairs are independent of one another, so this is
/// the level a scoring pool should dispatch at rather than the whole
/// specification. Run the callables in any order on any thread; `slot_mean`
/// over their values in term order is exactly what @ref semantic_similarity
/// returns for the same arguments.
///
/// The callables hold both specifications by reference, so neither may be
/// destroyed before the last of them has run.
///
/// @param specification       The first specification to compare (non-empty)
/// @param other_specification The second specification to compare (non-empty)
/// @param step_count          The bound k on trace length for model counting
/// @return                    The counted terms, fixed sum and slot count
SemanticTerms semantic_similarity_terms(
    const Specification& specification,
    const Specification& other_specification, std::size_t step_count);
