#pragma once

/// @file tlsf/seeding.hpp
/// @brief Single-conjunct faults seeded into a realisable TLSF specification,
///        for the TLSF seeded corpus: each edit strengthens one guarantee-side
///        conjunct at a node of determinate polarity, moves one sideways, or
///        drops one assumption.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "prop_formula.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

/// How a seeded edit relates to the conjunct it replaces.
enum class SeedRelation : std::uint8_t {
    /// The edit implies the conjunct by polarity alone: a node in positive
    /// position replaced by a stronger one, or one in negative position by a
    /// weaker one. It may still be equivalent to it; `compare` decides.
    Stronger,
    /// Nothing is known: a flipped literal, a swapped signal or a reversed
    /// implication. `compare` decides the specification's relation to its
    /// base, as the FRETISH sideways corpus does.
    Sideways,
};

/// The name `index.tsv` gives @p relation: "stronger" or "sideways".
const char* seed_relation_name(SeedRelation relation);

/// One seeded fault: conjunct @p m_index of section @p m_section of the base
/// replaced by @p m_formula, or tombstoned when @p m_drop is set.
struct SeededEdit {
    SectionKind m_section = SectionKind::Guarantee;
    /// The conjunct's position in its section.
    std::size_t m_index = 0;
    /// The fault class. At a node in positive position:
    ///
    /// - `drop-disjunct`: `a | b` to `a` or `b`;
    /// - `drop-antecedent`: `a -> b` to `b`;
    /// - `tighten-eventually`: `F a` to `X a`;
    /// - `eventually-to-always`: `F a` to `G a`;
    /// - `strong-until`: `a W b` to `a U b`;
    /// - `narrow-literal`: a literal `l` to `l & m`, `m` a literal over
    ///   another signal of the section's pool.
    ///
    /// At a node in negative position (under a negation or in an antecedent):
    ///
    /// - `drop-conjunct`: `a & b` to `a` or `b`;
    /// - `always-to-eventually`: `G a` to `F a`;
    /// - `next-to-eventually`: `X a` to `F a`;
    /// - `weak-until`: `a U b` to `a W b`;
    /// - `widen-literal`: a literal `l` to `l | m`.
    ///
    /// At any node, the sideways classes:
    ///
    /// - `flip-literal`: an atom negated, or its negation removed;
    /// - `swap-signal`: an atom replaced by another signal of the same kind
    ///   (input for input, output for output) in the section's pool;
    /// - `reverse-implication`: `a -> b` to `b -> a`.
    ///
    /// And, on the assumption side, `drop-assumption`: one live conjunct of
    /// INITIALLY, REQUIRE or ASSUME tombstoned.
    std::string m_edit;
    /// The edited conjunct; unused by `drop-assumption`.
    Formula m_formula;
    /// Whether the edit tombstones the conjunct.
    bool m_drop = false;
    SeedRelation m_relation = SeedRelation::Sideways;
};

/// Every single-conjunct fault of @p base, in a fixed order: the live
/// guarantee-side conjuncts (PRESET, ASSERT, GUARANTEE) one by one, each
/// node in pre-order, then the drops of the live assumption-side conjuncts.
/// A node under a biconditional has no polarity and takes only the sideways
/// classes. The constants `true` and `false` are never edited. An edit that
/// leaves the conjunct unchanged, repeats an earlier edit of the same
/// conjunct, or makes it equal to another live conjunct of its section is
/// left out.
///
/// The pool of a PRESET conjunct is the outputs, as basic TLSF requires an
/// initial condition to be over its own side's signals; that of an ASSERT or
/// GUARANTEE conjunct is the inputs and the outputs.
std::vector<SeededEdit> seeded_edits(const Specification& base);

/// @p base with @p edit applied.
Specification apply_seeded_edit(const Specification& base,
                                const SeededEdit& edit);

}  // namespace tlsf
