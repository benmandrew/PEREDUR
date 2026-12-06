#pragma once

/// @file decided_index.hpp
/// @brief A bit-row index over decided realizability queries, for the
///        subsumption passes of RealizabilityChecker.

#include <cstddef>
#include <cstdint>
#include <vector>

/// An index over a list of decided realizability queries, each a sorted
/// assumption id set and a sorted guarantee id set, for the subsumption passes
/// of RealizabilityChecker.
///
/// Each id has one bit row per side, bit `i` set when entry `i` holds the id,
/// so a query works over 64 entries at a time. The subsumption pass ANDs the
/// rows of the query's ids; the rule pass adds up how many of them each entry
/// lacks, saturating at 8. Either way the entries ruled out are ones the full
/// test would reject too, and the rest come back in insertion order, so a
/// pass reading only them finds the same first match it found reading every
/// entry.
class DecidedIndex {
   public:
    /// Appends an entry. Both id lists must be sorted and duplicate-free.
    void add(const std::vector<int>& assumptions,
             const std::vector<int>& guarantees, bool realizable);

    /// The number of entries added.
    [[nodiscard]] std::size_t size() const { return m_n_entries; }

    /// The entries that can subsume the query, in insertion order: a
    /// realizable entry holding every query guarantee, or an unrealizable one
    /// holding every query assumption.
    [[nodiscard]] std::vector<std::size_t> subsumption_candidates(
        const std::vector<int>& assumptions,
        const std::vector<int>& guarantees) const;

    /// The entries, in insertion order, that lack at most @p limit of the
    /// query's ids on each side and hold at most @p limit ids the query
    /// lacks on each side. @p limit must be below 8.
    [[nodiscard]] std::vector<std::size_t> near_candidates(
        const std::vector<int>& assumptions, const std::vector<int>& guarantees,
        std::size_t limit) const;

   private:
    /// Per 64-entry word, a bit-sliced count of the query ids each entry
    /// lacks: its three low bits, and a flag set once it passes 7.
    struct MissingCounts {
        std::vector<std::uint64_t> m_bit0;
        std::vector<std::uint64_t> m_bit1;
        std::vector<std::uint64_t> m_bit2;
        std::vector<std::uint64_t> m_over;
    };

    /// Per 64-entry word, the entries holding every one of @p ids.
    [[nodiscard]] std::vector<std::uint64_t> holding_all(
        const std::vector<std::vector<std::uint64_t>>& rows,
        const std::vector<int>& ids) const;
    [[nodiscard]] MissingCounts missing(
        const std::vector<std::vector<std::uint64_t>>& rows,
        const std::vector<int>& ids) const;
    /// The bits of @p word that stand for an entry.
    [[nodiscard]] std::uint64_t valid_bits(std::size_t word) const;
    [[nodiscard]] std::size_t n_words() const {
        return (m_n_entries + 63) / 64;
    }

    std::size_t m_n_entries = 0;
    std::vector<std::vector<std::uint64_t>> m_assumption_rows;
    std::vector<std::vector<std::uint64_t>> m_guarantee_rows;
    std::vector<std::uint64_t> m_realizable;
    std::vector<std::size_t> m_n_assumptions;
    std::vector<std::size_t> m_n_guarantees;
};
