#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>

#include "fitness/transfer_matrix.hpp"

/// The most cubes count_dnf_label's split count visits, summed over its
/// splits, before it hands a label to the model counter. The widest label
/// measured visits about 2^25.
inline constexpr std::size_t k_dnf_split_work_limit = std::size_t{1} << 28;

/// Counts the models of a HOA guard label written as a disjunction of cubes,
/// such as `0&!1 | !0&2`, over the AP indices the label mentions.
///
/// ltl2tgba can spell a guard as a flat list of near-minterms, too wide to
/// enumerate. Three jarvis-gideon labels list 110,592 cubes over 33 atoms,
/// 55,296 over 37 and 604,800 over 36. The first one's Tseitin encoding is a
/// 5.9M-variable CNF that ganak does not finish in 600 s, and ganak had not
/// counted the negation of either of the others after 8 minutes. Over at most
/// 64 atoms, the cubes are counted by splitting on one atom at a time,
/// memoised on the cubes left, which takes under 100 splits on each label
/// measured. Past @p work_limit cubes visited, the count is 2^n less the
/// models of the label's negation, which is a CNF with one clause per cube and
/// no auxiliary variable; @p count_cnf counts that CNF, given as DIMACS text.
///
/// Returns no answer for a label that is not a disjunction of cubes over AP
/// indices: parentheses, `t`, `f` or anything else outside `!`, `&`, `|`,
/// digits and blanks.
[[nodiscard]] std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf,
    std::size_t work_limit = k_dnf_split_work_limit);
