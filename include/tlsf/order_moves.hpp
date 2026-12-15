#pragma once

/// @file tlsf/order_moves.hpp
/// @brief The proved steps back towards an original that the output climb
///        takes on TLSF specifications.

#include <cstdint>
#include <vector>

#include "genetic/order_step.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

/// What a step of the climb changes in one slot: its formula.
enum class SlotField : std::uint8_t { Formula };

/// One proved strengthening of a TLSF specification.
using Step = OrderStep<Specification, SlotField>;

/// The proved one-slot steps from @p current towards @p original. A formula
/// that differs from the original's in the same slot takes the original's; a
/// tombstoned guarantee is restored; an appended assumption is dropped. Each
/// step is kept only where classify_move() proves it stronger. The slot a step
/// records indexes assumption_slots() or guarantee_slots() of @p current.
std::vector<Step> steps_towards(const Specification& current,
                                const Specification& original);

/// The Site steps of the output climb (`[filters] climb_formula_sites`): for
/// each live slot whose formula differs from the original's, the
/// formula_site_candidates strictly between the formula and its combination
/// with the original's (`&` for a guarantee, `|` for an assumption), a
/// guarantee strengthening and an assumption weakening. The oracle
/// is the rule, and the satisfiability of `stronger & !weaker` where the rule
/// proves nothing. Each step is kept only where classify_move proves it
/// stronger, as for steps_towards.
std::vector<Step> site_steps(const Specification& current,
                             const Specification& original);

}  // namespace tlsf
