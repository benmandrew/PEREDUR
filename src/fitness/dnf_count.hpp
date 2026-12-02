#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>

#include "fitness/transfer_matrix.hpp"

/// The most assignments count_dnf_label lists before it hands a label to the
/// model counter: 2^22 64-bit masks, 32 MiB.
inline constexpr std::size_t k_dnf_expansion_limit = std::size_t{1} << 22;

/// Counts the models of a HOA guard label written as a disjunction of cubes,
/// such as `0&!1 | !0&2`, over the AP indices the label mentions.
///
/// ltl2tgba can spell a guard as a flat list of near-minterms. One
/// jarvis-gideon label lists 110,592 distinct cubes over 33 atoms, each naming
/// all 33, and another lists 55,296 cubes of 36 or 37 literals over 37 atoms.
/// Both are too wide to enumerate. The first one's Tseitin encoding is a
/// 5.9M-variable CNF that ganak does not finish in 600 s, and ganak had not
/// finished the second one's negation after 8 minutes. A cube of k literals
/// over n atoms covers 2^(n - k) assignments, so where the cubes cover at most
/// @p expansion_limit in total, they are listed as bit masks and the distinct
/// ones counted. Otherwise the count is 2^n less the models of the label's
/// negation, which is a CNF with one clause per cube and no auxiliary
/// variable; @p count_cnf counts that CNF, given as DIMACS text.
///
/// Returns no answer for a label that is not a disjunction of cubes over AP
/// indices: parentheses, `t`, `f` or anything else outside `!`, `&`, `|`,
/// digits and blanks.
[[nodiscard]] std::optional<Count> count_dnf_label(
    const std::string& label,
    const std::function<Count(const std::string&)>& count_cnf,
    std::size_t expansion_limit = k_dnf_expansion_limit);
