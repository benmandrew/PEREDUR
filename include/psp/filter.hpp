#pragma once

/// @file psp/filter.hpp
/// @brief The whole-specification implication check and the valid-guarantee
///        test for psp::Specification, which the offline drivers use.

#include <optional>

#include "config/enums.hpp"
#include "psp/specification.hpp"
#include "runner/black.hpp"

namespace psp {

/// Whether @p from implies @p dest: true when `from.to_ltl() &
/// !dest.to_ltl()` is unsatisfiable, false when it is satisfiable, and
/// nothing when the query is undecided. Exact, as the FRETISH `spec_implies`
/// is, and shortened in the same way: where every live assumption of @p from
/// is covered by rule (residual_destination in psp/implication.hpp), the query
/// leaves out the guarantees of @p dest that @p from covers, and answers true
/// with no query where it covers them all. An undecided query is counted in
/// ImplicationFilterStats::n_timeouts.
std::optional<bool> spec_implies(const Specification& from,
                                 const Specification& dest,
                                 SatisfiabilityChecker& checker);

/// Whether @p from implies @p dest under @p order: the whole-lowering query
/// above for ImplicationOrder::Implication, and for Pair the two side queries
/// the FRETISH `spec_implies` asks, with the requirements uncovered_lowerings
/// leaves.
std::optional<bool> spec_implies(const Specification& from,
                                 const Specification& dest,
                                 SatisfiabilityChecker& checker,
                                 ImplicationOrder order);

/// Whether some live guarantee of @p spec holds on every trace the live
/// assumptions admit: `A & !g` unsatisfiable. False where no assumption is
/// live, which has_valid_guarantee covers. An undecided query reads as not
/// valid.
bool has_guarantee_valid_under_assumptions(const Specification& spec,
                                           SatisfiabilityChecker& checker);

/// Whether some live guarantee of @p spec is valid, and so demands nothing.
/// A guarantee whose check is undecided reads as falsifiable, as on the
/// other two paths.
bool has_valid_guarantee(const Specification& spec,
                         SatisfiabilityChecker& checker);

}  // namespace psp
