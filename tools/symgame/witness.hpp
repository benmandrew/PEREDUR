#pragma once

// `symgame --witness`: an accepting lasso for one LTL formula, found by the
// on-the-fly emptiness check behind Spot 2.16.1's `ltlfilt --satisfiable`.
// See witness.cpp, and "Satisfiability route" in docs/dev/performance.md.

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <spot/tl/formula.hh>

namespace symgame {

/// An ultimately periodic word: `m_letters[m_loop..]` repeats forever. Each
/// letter holds the atoms true at that position; every other atom is false.
struct Lasso {
    std::vector<std::set<std::string>> m_letters;
    std::size_t m_loop = 0;
};

/// The largest lasso witness() returns. Past it the answer is nullopt.
constexpr std::size_t k_max_witness_positions = 4096;

/// A word Spot's on-the-fly check accepts, read back from the accepting cycle
/// it stops at. Nullopt where the check finds the formula unsatisfiable, the
/// formula is quantified, or the word would be longer than
/// `k_max_witness_positions`.
///
/// Not a proof: Spot 2.16.1's check accepts some unsatisfiable formulae, and
/// then the word it returns is not a model. The caller checks the word against
/// the formula.
std::optional<Lasso> witness(const spot::formula& formula);

}  // namespace symgame
