#include "runner/decided_index.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

void set_bit(std::vector<std::vector<std::uint64_t>>& rows, int conjunct_id,
             std::size_t entry) {
    assert(conjunct_id >= 0);
    const auto row_index = static_cast<std::size_t>(conjunct_id);
    if (rows.size() <= row_index) {
        rows.resize(row_index + 1);
    }
    std::vector<std::uint64_t>& row = rows[row_index];
    if (row.size() <= entry / 64) {
        row.resize((entry / 64) + 1, 0);
    }
    row[entry / 64] |= std::uint64_t{1} << (entry % 64);
}

// The row of @p conjunct_id, or an empty one for an id no entry holds. A row
// stops at the word of the last entry holding its id, and reads zero beyond.
const std::vector<std::uint64_t>& row_of(
    const std::vector<std::vector<std::uint64_t>>& rows, int conjunct_id) {
    static const std::vector<std::uint64_t> k_empty;
    const auto row_index = static_cast<std::size_t>(conjunct_id);
    return row_index < rows.size() ? rows[row_index] : k_empty;
}

// The entries @p word_mask lets through and @p keep accepts, in entry order.
template <typename Keep>
std::vector<std::size_t> collect(const std::vector<std::uint64_t>& word_mask,
                                 Keep keep) {
    std::vector<std::size_t> out;
    for (std::size_t word = 0; word < word_mask.size(); ++word) {
        std::uint64_t bits = word_mask[word];
        while (bits != 0) {
            const auto bit = static_cast<std::size_t>(__builtin_ctzll(bits));
            bits &= bits - 1;
            const std::size_t entry = (word * 64) + bit;
            if (keep(word, bit, entry)) {
                out.push_back(entry);
            }
        }
    }
    return out;
}

}  // namespace

void DecidedIndex::add(const std::vector<int>& assumptions,
                       const std::vector<int>& guarantees, bool realizable) {
    const std::size_t entry = m_n_entries++;
    for (const int conjunct_id : assumptions) {
        set_bit(m_assumption_rows, conjunct_id, entry);
    }
    for (const int conjunct_id : guarantees) {
        set_bit(m_guarantee_rows, conjunct_id, entry);
    }
    if (m_realizable.size() <= entry / 64) {
        m_realizable.push_back(0);
    }
    if (realizable) {
        m_realizable[entry / 64] |= std::uint64_t{1} << (entry % 64);
    }
    m_n_assumptions.push_back(assumptions.size());
    m_n_guarantees.push_back(guarantees.size());
}

std::uint64_t DecidedIndex::valid_bits(std::size_t word) const {
    const std::size_t tail = m_n_entries % 64;
    return word + 1 < n_words() || tail == 0 ? ~std::uint64_t{0}
                                             : (std::uint64_t{1} << tail) - 1;
}

std::vector<std::uint64_t> DecidedIndex::holding_all(
    const std::vector<std::vector<std::uint64_t>>& rows,
    const std::vector<int>& ids) const {
    std::vector<std::uint64_t> held(n_words(), ~std::uint64_t{0});
    for (const int conjunct_id : ids) {
        const std::vector<std::uint64_t>& row = row_of(rows, conjunct_id);
        const std::size_t shared = std::min(row.size(), held.size());
        for (std::size_t word = 0; word < shared; ++word) {
            held[word] &= row[word];
        }
        std::fill(held.begin() + static_cast<std::ptrdiff_t>(shared),
                  held.end(), 0);
    }
    return held;
}

// A ripple-carry add of one into the counter of every entry lacking the id,
// over three bit slices and a sticky overflow.
DecidedIndex::MissingCounts DecidedIndex::missing(
    const std::vector<std::vector<std::uint64_t>>& rows,
    const std::vector<int>& ids) const {
    const std::size_t words = n_words();
    MissingCounts counts{std::vector<std::uint64_t>(words, 0),
                         std::vector<std::uint64_t>(words, 0),
                         std::vector<std::uint64_t>(words, 0),
                         std::vector<std::uint64_t>(words, 0)};
    const auto add_one = [&counts](std::size_t word, std::uint64_t lacking) {
        const std::uint64_t carry1 = counts.m_bit0[word] & lacking;
        counts.m_bit0[word] ^= lacking;
        const std::uint64_t carry2 = counts.m_bit1[word] & carry1;
        counts.m_bit1[word] ^= carry1;
        counts.m_over[word] |= counts.m_bit2[word] & carry2;
        counts.m_bit2[word] ^= carry2;
    };
    for (const int conjunct_id : ids) {
        const std::vector<std::uint64_t>& row = row_of(rows, conjunct_id);
        const std::size_t shared = std::min(row.size(), words);
        for (std::size_t word = 0; word < shared; ++word) {
            add_one(word, ~row[word]);
        }
        for (std::size_t word = shared; word < words; ++word) {
            add_one(word, ~std::uint64_t{0});
        }
    }
    return counts;
}

std::vector<std::size_t> DecidedIndex::subsumption_candidates(
    const std::vector<int>& assumptions,
    const std::vector<int>& guarantees) const {
    const std::vector<std::uint64_t> all_assumptions =
        holding_all(m_assumption_rows, assumptions);
    const std::vector<std::uint64_t> all_guarantees =
        holding_all(m_guarantee_rows, guarantees);
    std::vector<std::uint64_t> mask(n_words(), 0);
    for (std::size_t word = 0; word < mask.size(); ++word) {
        mask[word] = ((m_realizable[word] & all_guarantees[word]) |
                      (~m_realizable[word] & all_assumptions[word])) &
                     valid_bits(word);
    }
    return collect(mask, [](std::size_t /*word*/, std::size_t /*bit*/,
                            std::size_t /*entry*/) { return true; });
}

std::vector<std::size_t> DecidedIndex::near_candidates(
    const std::vector<int>& assumptions, const std::vector<int>& guarantees,
    std::size_t limit) const {
    assert(limit < 8);
    const MissingCounts lacked_assumptions =
        missing(m_assumption_rows, assumptions);
    const MissingCounts lacked_guarantees =
        missing(m_guarantee_rows, guarantees);
    std::vector<std::uint64_t> mask(n_words(), 0);
    for (std::size_t word = 0; word < mask.size(); ++word) {
        mask[word] = ~(lacked_assumptions.m_over[word] |
                       lacked_guarantees.m_over[word]) &
                     valid_bits(word);
    }
    const auto count_at = [](const MissingCounts& counts, std::size_t word,
                             std::size_t bit) {
        return static_cast<std::size_t>(
            ((counts.m_bit0[word] >> bit) & 1U) |
            (((counts.m_bit1[word] >> bit) & 1U) << 1U) |
            (((counts.m_bit2[word] >> bit) & 1U) << 2U));
    };
    // An entry lacking `lacked` of the query's `n_query` ids shares the rest,
    // so it holds `n_entry - (n_query - lacked)` ids the query lacks.
    const auto within = [limit](std::size_t lacked, std::size_t n_query,
                                std::size_t n_entry) {
        return lacked <= limit && n_entry + lacked <= n_query + limit;
    };
    return collect(
        mask, [&](std::size_t word, std::size_t bit, std::size_t entry) {
            return within(count_at(lacked_assumptions, word, bit),
                          assumptions.size(), m_n_assumptions[entry]) &&
                   within(count_at(lacked_guarantees, word, bit),
                          guarantees.size(), m_n_guarantees[entry]);
        });
}
