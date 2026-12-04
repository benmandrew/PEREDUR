#pragma once

/// @file formula_sites.hpp
/// @brief The finer formula steps of the output climb: replacements for one
///        formula field that lie strictly between the field and its
///        combination with the original's, built at the subformulae where the
///        two differ. Shared by FRETISH, PSP and TLSF; draws no random number.

#include <functional>
#include <optional>
#include <vector>

#include "genetic/monotone.hpp"
#include "prop_formula.hpp"

/// Whether the first formula implies the second: true or false where decided,
/// nothing where not. A propositional oracle always decides; an LTL one can
/// time out, and every check reads an undecided answer the cautious way.
using FormulaImplication =
    std::function<std::optional<bool>(const Formula&, const Formula&)>;

/// The replacements for @p current that move it in @p direction towards
/// @p original, finer than the whole-field combination.
///
/// Write `c` for @p current, `o` for @p original and `j` for their
/// combination in @p direction (`c & o` to strengthen, `c | o` to weaken).
/// Each result `r` is proved by @p implies, or by construction, to lie
/// strictly between `c` and `j`: under Strengthen, `r` implies `c`, `j`
/// implies `r`, `c` does not imply `r`, and `r` does not imply `o` (so `r` is
/// not `j` again); Weaken is the dual. A check @p implies leaves undecided
/// drops the candidate.
///
/// The two formulae are walked together from the root, a child pairing with
/// the child in the same position wherever the two nodes have the same kind.
/// The candidates come in four groups, in this order:
///
/// 1. each paired site below the root where the subtrees differ, reverted to
///    the original's subtree;
/// 2. at each differing site, the root included, each operand dropped from a
///    disjunction where a stronger site moves the whole in @p direction, or
///    from a conjunction where a weaker one does, which undoes an added
///    operand;
/// 3. each differing site below the root combined with the original's under
///    the connective its polarity calls for (`&` where a stronger site moves
///    the whole in @p direction, `|` where a weaker one does, none under an
///    `<->`);
/// 4. at each differing site, the root included, the site combined with each
///    top-level operand of the original's subtree that it lacks, under the
///    connective of group 3: at the root, `c & o_i` for each top-level
///    conjunct `o_i` of `o` under Strengthen.
///
/// Sites are visited in pre-order, so a shallower site comes first within a
/// group. Results are distinct.
std::vector<Formula> formula_site_candidates(const Formula& current,
                                             const Formula& original,
                                             MonotoneDirection direction,
                                             const FormulaImplication& implies);
