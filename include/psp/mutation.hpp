#pragma once

/// @file mutation.hpp
/// @brief The PSP operators: the per-slot mutator, which moves the pattern,
///        the scope and the count along their orders and rewrites P, S, Q
///        and R by polarity; the whole-specification mutation, the structural
///        parts of which are templated with FRETISH's; and crossover.

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

#include "config/enums.hpp"
#include "genetic/mutation.hpp"
#include "genetic/random_source.hpp"
#include "prop_formula.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"

struct Config;

namespace psp {

/// What the per-slot mutator draws from, computed once per mutation.
struct MutationPoolData {
    /// Inputs then outputs.
    std::vector<std::string> atoms;
    /// The inputs where there are any, else `atoms`: the pool for a
    /// trigger (P where the pattern also reads S) and for Q and R, which the
    /// lowering reads at the current point.
    std::vector<std::string> condition_atoms;
    /// Every distinct formula in the live non-fixed requirements, sorted: the
    /// donations a field newly read after a pattern or scope move takes.
    std::vector<Formula> formulas;
    /// Every distinct count in the live requirements, sorted: the donations
    /// the count arm and the pattern arm may move to.
    std::vector<std::size_t> counts;
};

/// What the PSP arms did over a run, recorded in run.json under `psp`. Each
/// counts a move that changed its field; zero on the other paths.
struct PspMoveStats {
    /// Pattern moves along a covering edge (`psp.p_pattern`).
    inline static std::atomic<std::size_t> n_pattern{0};
    /// Scope moves along a covering edge (`psp.p_scope_kind`).
    inline static std::atomic<std::size_t> n_scope{0};
    /// Count moves (`psp.p_count`).
    inline static std::atomic<std::size_t> n_count{0};
    /// Formula fields newly read after a pattern or scope move, each filled
    /// with a donated formula.
    inline static std::atomic<std::size_t> n_donated{0};
    /// Formula rewrites in the monotone form, along the field's polarity.
    inline static std::atomic<std::size_t> n_monotone{0};
    /// Free formula rewrites.
    inline static std::atomic<std::size_t> n_free{0};
    /// Crossovers that changed the first parent.
    inline static std::atomic<std::size_t> n_crossovers{0};
};

/// The pools of @p spec.
MutationPoolData mutation_pool_data(const Specification& spec);

/// Slot @p req moved in @p direction, in exactly one field. The field is
/// drawn with draw_weighted among those the requirement has, weighted by its
/// `[psp]` key, so a field at 0 is never drawn and costs no draw. The count
/// is offered only on a bounded pattern, and a formula field only where the
/// requirement reads it and its atom pool is not empty:
///
/// - `psp.p_pattern`: a covering edge of the pattern order under the scope's
///   class, over the base patterns and the bounded ones at the slot's count
///   and the donated counts;
/// - `psp.p_scope_kind`: a covering edge of the scope order in the pattern's
///   cell;
/// - `psp.p_count`: the count halved or doubled, or a donated count, in the
///   direction's sense, between 1 and k_max_count;
/// - `psp.p_p` to `psp.p_z`: a rewrite of the field, a
///   monotone one (under `mutation.p_monotone`) in the direction the field's
///   polarity gives, and a free one where it has none.
///
/// A field the requirement reads after a pattern or scope move and did not
/// before takes a donated formula (one next_index); a field it no longer
/// reads is dropped. @p free_rewrite, where given, is set when the formula
/// rewrite was a free one. A fixed requirement comes back unchanged.
Requirement mutate_requirement(const Requirement& req,
                               const MutationPoolData& pools,
                               Direction direction,
                               const RandomSource& random_source,
                               const Config& cfg, bool* free_rewrite);

/// The PSP whole-specification mutation: the structural actions (add an
/// assumption, tombstone a guarantee), two-way mutation in every
/// GateRealizable mode, blame narrowing and the slot draw, all from the
/// template FRETISH's mutate_specification is an instance of.
Specification mutate_specification(
    const Specification& specification, const RandomSource& random_source,
    const Config& cfg, const ParentContextT<Specification>* parent = nullptr,
    bool* stepped = nullptr);

/// Crossover of @p first with @p second, as the FRETISH
/// crossover_specifications does it: for the assumptions and again for the
/// guarantees, a target slot of @p first and a donor slot of @p second, drawn
/// uniformly and independently over the live, weakenable, non-fixed slots, are
/// crossed into the target slot (crossover_one_pair). Every field is crossed:
/// the pattern, its count with it, and the scope are each taken from one
/// parent on a coin, and each formula field the result reads is the FRETISH
/// subformula graft (crossover_formula) of the two parents' fields, or the one
/// parent's where only one has it. Returns @p first unchanged where the
/// parents' atoms differ or the result loses a slot to deduplication.
Specification crossover_specifications(const Specification& first,
                                       const Specification& second,
                                       const RandomSource& random_source);

}  // namespace psp
