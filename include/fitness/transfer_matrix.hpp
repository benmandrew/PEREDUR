#pragma once

/// @file transfer_matrix.hpp
/// @brief TransferSystem type and construction: finite-state automaton
///        (via ltlf2dfa + Ganak) used for bounded trace model counting.

#include <cassert>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "requirement.hpp"

/// Trace counts are only ever consumed as ratios cast to double, so exponent
/// range matters and exact integer width does not. x87 80-bit long double is
/// exact to 2^64 (same as uint64) but reaches 2^16384 rather than 2^128.
// NOLINTNEXTLINE(google-runtime-float): the range above is the point.
using Count = long double;

// Two things below depend on Count being floating-point and break silently
// under an integral one: the isfinite overflow checks here, and max_exponent in
// semantic_similarity's max_representable_step_count.
static_assert(std::is_floating_point_v<Count>, "Count must be floating-point");

// x87 80-bit long double gives the 2^64-exact mantissa and 2^16384 range the
// model counting is sized for (see max_representable_step_count). Where the
// platform aliases long double to double -- MSVC, 32-bit ARM -- the code still
// runs: the bound clamps itself ~16x shallower off max_exponent and scores lose
// ~3 significant digits, so only atom-rich deep-horizon specs are affected.
// Warn rather than block. #pragma message is a note (not a warning), so it
// survives -Werror on exactly those targets, where #warning would wrongly fail
// the build. clang-tidy, which defines __clang_analyzer__, would promote the
// note to an error under WarningsAsErrors, and cpplint rejects a NOLINT naming
// clang-diagnostic-#pragma-messages, so the note is skipped there.
#if (LDBL_MANT_DIG < 64 || LDBL_MAX_EXP < 16384) && !defined(__clang_analyzer__)
#pragma message(                                                      \
    "peredur: long double is narrower than x87 here; model-counting " \
    "range is ~16x shallower and scores lose ~3 digits. Supported, "  \
    "but atom-rich deep-horizon specs are bound-limited.")
#endif

/// Checks for overflow when adding two Count values and stores the result
/// if no overflow occurs.
/// @param lhs Left-hand side operand
/// @param rhs Right-hand side operand
/// @param result Output parameter to store the sum if no overflow
/// @return true if overflow would occur, false otherwise
inline bool count_add_overflow(Count lhs, Count rhs, Count& result) {
    result = lhs + rhs;
    return !std::isfinite(result);
}

/// Checks for overflow when multiplying two Count values and stores the result
/// if no overflow occurs.
/// @param lhs Left-hand side operand
/// @param rhs Right-hand side operand
/// @param result Output parameter to store the product if no overflow
/// @return true if overflow would occur, false otherwise
inline bool count_mul_overflow(Count lhs, Count rhs, Count& result) {
    result = lhs * rhs;
    return !std::isfinite(result);
}

/// Parses a count value from a decimal string representation. Digits beyond
/// Count's 64-bit mantissa are rounded, not rejected.
/// @param text A string of decimal digits
/// @return The parsed Count value
inline Count parse_count_decimal_or_throw(std::string_view text) {
    assert(!text.empty());
    Count value = 0;
    for (const char character : text) {
        assert(std::isdigit(static_cast<unsigned char>(character)));
        const auto digit = static_cast<Count>(character - '0');
        value = (value * 10) + digit;
    }
    // Above 2^64 the accumulation loses precision; that is acceptable for
    // Ganak model counts used as weights. Saturating to infinity is not.
    assert(std::isfinite(value));
    return value;
}

/// One weighted transition of a TransferSystem: m_weight valuations take
/// state m_from to state m_to.
struct TransferEdge {
    std::size_t m_from = 0;
    std::size_t m_to = 0;
    Count m_weight = 0;
};

/// An automaton representation for model counting: the weighted transitions
/// of a finite-state automaton for a requirement, from which the number of
/// satisfying traces follows by stepping a vector of per-state counts. State 0
/// is the initial state. The edges are kept as a list: ltlf2dfa can return
/// some 16,000 states with few transitions each, whose dense matrix of long
/// doubles would need 4 GiB.
struct TransferSystem {
    /// The number of states.
    std::size_t m_n_states = 0;
    /// The transitions, in any order. Two edges may join the same pair of
    /// states; their weights add.
    std::vector<TransferEdge> m_edges;
    /// Accepting weights a, where a[i] is the number of valuations taking
    /// state i along an accepting transition: those that end an accepted
    /// trace there. One entry per state.
    std::vector<Count> m_accepting_weights;
};

/// Returns the number of unique atoms across all four formulas of two
/// requirements. Used to establish a shared atom universe for semantic
/// similarity computations.
std::size_t count_joint_atoms(const Requirement& req1, const Requirement& req2);

/// Constructs a TransferSystem directly from an LTL formula string via
/// ltlf2dfa, which reads the formula over finite traces, given the total atom
/// universe size used for transition weighting. Exposed so callers (e.g.
/// semantic similarity) can cache the resulting trace counts on the same (ltl,
/// n_total_atoms) key used here, rather than only on the requirement objects
/// themselves.
TransferSystem build_transfer_system_from_ltl(const std::string& ltl,
                                              std::size_t n_total_atoms);
