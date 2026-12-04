#pragma once

/// @file spot_rules.hpp
/// @brief Spot's syntactic implication, in process.

#include <optional>
#include <string>

namespace spot_rules {

/// Whether Spot's `tl_simplifier::syntactic_implication` proves that
/// @p lhs implies @p rhs, both LTL in Spot's syntax, after rewriting each
/// with `unabbreviate(f, "ie")` and `negative_normal_form`: Spot's rules do
/// not see through `->` or `<->`. Sound and incomplete: false means not
/// proved. Nothing where either side does not parse.
///
/// Spot's formula store is not thread-safe, so every call holds one
/// process-wide lock. Launches no process and draws nothing.
std::optional<bool> syntactic_implication(const std::string& lhs,
                                          const std::string& rhs);

}  // namespace spot_rules
