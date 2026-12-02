#pragma once

#include <functional>
#include <optional>
#include <string>

#include "fitness/transfer_matrix.hpp"

/// Counts the models of a HOA guard label written as a disjunction of cubes,
/// such as `0&!1 | !0&2`, over the AP indices the label mentions.
///
/// ltl2tgba can spell a guard as a flat list of minterms: one jarvis-gideon
/// label lists 110,592 distinct cubes over 33 atoms, each naming all 33. That
/// is too wide to enumerate, and its Tseitin encoding is a 5.9M-variable CNF
/// that ganak does not finish in 600 s. A disjunction of cubes needs neither.
/// Where every cube names every variable, the cubes are disjoint single
/// assignments and the count is the number of distinct cubes. Otherwise the
/// count is 2^n less the models of the label's negation, which is a CNF with
/// one clause per cube and no auxiliary variable; @p count_cnf counts that
/// CNF, given as DIMACS text.
///
/// Returns no answer for a label that is not a disjunction of cubes over AP
/// indices: parentheses, `t`, `f` or anything else outside `!`, `&`, `|`,
/// digits and blanks.
[[nodiscard]] std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf);
