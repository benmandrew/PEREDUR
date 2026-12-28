#pragma once

/// @file symbolic.hpp
/// @brief The symbolic realizability backend's side of the checker: the role
///        of each conjunct, the syntax screen, and reading tools/symgame's
///        answer. Private to `src/`; see "Symbolic realizability backend" in
///        docs/dev/performance.md.

#include <optional>
#include <string>
#include <vector>

#include "runner/breach.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"

namespace symbolic {

/// One conjunct of a query, with its role in
/// `!(&H) | ((&O) & ((&A) -> (&G)))`.
struct Conjunct {
    char m_role = 'G';
    std::string m_ltl;
};

/// The conjuncts @p sides describe, each with its role, or nullopt when the
/// sides do not describe a whole query in a shape this backend knows. FRETISH
/// sides (an empty scope, no tags) lower as `(&A) -> (&G)`. TLSF sides are
/// tagged by section and lower as `tlsf::Specification::to_ltl_formula` does,
/// the Strict weak-until term becoming one O conjunct of its own.
std::optional<std::vector<Conjunct>> roles_of(const SpecificationSides& sides);

/// The conjuncts @p sides describe, as tools/breach takes them: each with its
/// role in the query, and `D` where it is one of the guarantees. Under Strict
/// the ASSERT invariants are guarantees that the query holds only inside its
/// weak-until term. Empty when `roles_of` gives nothing.
std::vector<BreachConjunct> breach_conjuncts(const SpecificationSides& sides);

/// Whether the syntax screen proves @p conjunct outside the fragment its role
/// admits, so that the tool would decline it: a temporal operator under H, and
/// `F G p` with p a non-constant Boolean formula, under any number of `G`,
/// under A or G. A conjunct it cannot read is left to the tool.
bool screened_out(const Conjunct& conjunct);

/// The key under which a declined conjunct is remembered: its role and its
/// renamed form, support being invariant under renaming atoms.
std::string decline_key(const Conjunct& conjunct);

/// The query text tools/symgame reads on stdin.
std::string query_text(const std::vector<Conjunct>& conjuncts,
                       const std::vector<std::string>& inputs,
                       const std::vector<std::string>& outputs);

/// What one tools/symgame run said.
struct Outcome {
    std::optional<bool> m_verdict;
    /// Whether it declined. m_declined_index is the conjunct it named, when it
    /// named one.
    bool m_declined = false;
    std::optional<std::size_t> m_declined_index;
    /// Neither a verdict, a decline nor a timeout: a crash, a BuDDy error or
    /// output nobody recognises. Never read as a verdict.
    bool m_error = false;
};

/// Reads @p result, a run of tools/symgame over @p n_conjuncts conjuncts.
Outcome read_outcome(const ProcessResult& result, std::size_t n_conjuncts);

}  // namespace symbolic
