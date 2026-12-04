#pragma once

/// @file tlsf/order_moves.hpp
/// @brief The section move on TLSF specifications, a sideways mutation, and
///        the proved steps back towards an original that the output climb
///        takes.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "genetic/order_step.hpp"
#include "prop_formula.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

/// What a step of the climb changes in one slot: its formula. The climb takes
/// no section steps, since the pair order relates no two sections.
enum class SlotField : std::uint8_t { Formula };

/// One proved strengthening of a TLSF specification.
using Step = OrderStep<Specification, SlotField>;

/// @p formula as it reads after moving from section @p from to @p dest of
/// @p spec, or nothing where the move is not one the format allows: PRESET
/// and GUARANTEE, and ASSUME and INITIALLY, unchanged; ASSERT φ to GUARANTEE
/// G φ and back; REQUIRE ψ to ASSUME G ψ and back. A move out of GUARANTEE
/// into ASSERT, or out of ASSUME into REQUIRE, needs a `G` at the root to take
/// off. A move into INITIALLY needs a propositional formula over the inputs,
/// and into PRESET one over the outputs. The pair order compares section by
/// section, so it relates no move: each is a sideways step, which
/// classify_move() calls incomparable.
std::optional<Formula> moved_formula(const Specification& spec,
                                     SectionKind from, SectionKind dest,
                                     const Formula& formula);

/// One section move a mutation may make: the live conjunct at @p m_index of
/// section @p m_from goes to the end of section @p m_to.
struct SectionMove {
    SectionKind m_from = SectionKind::Guarantee;
    std::size_t m_index = 0;
    SectionKind m_to = SectionKind::Guarantee;
};

/// Every section move moved_formula() allows on @p spec's live conjuncts, in
/// section order, then conjunct order, then target order. Draws nothing.
std::vector<SectionMove> section_moves(const Specification& spec);

/// @p spec with @p move made: the source conjunct tombstoned in place, so the
/// other slots keep their pairing with the original, and the moved formula
/// appended to the target section. @p move must come from section_moves().
Specification apply_section_move(const Specification& spec,
                                 const SectionMove& move);

/// The proved one-slot steps from @p current towards @p original. A formula
/// that differs from the original's in the same slot takes the original's; a
/// tombstoned guarantee is restored; an appended assumption is dropped. No
/// step moves a conjunct between sections. Each
/// step is kept only where classify_move() proves it stronger. The slot a step
/// records indexes assumption_slots() or guarantee_slots() of @p current.
std::vector<Step> steps_towards(const Specification& current,
                                const Specification& original);

}  // namespace tlsf
