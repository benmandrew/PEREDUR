#pragma once

// The implication relation over one set of specifications, for the drivers
// that need every verdict rather than the antichain: compare's grid,
// lint-ideals' redundancy report and maximal's quotient. The search's own
// sweep is antichain::merge_subsumed, which skips a pair once either side is
// dominated and so asks a different set of questions.
//
// Each driver used to ask its pairs one at a time through the language's
// implication call: compare without the fingerprint prefilter, lint-ideals
// serially, and maximal's quotient serially with a prefilter of its own.

#include <cstddef>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bounded_async.hpp"
#include "config/enums.hpp"
#include "filter/antichain.hpp"
#include "filter/implication.hpp"
#include "fingerprint/prefilter.hpp"
#include "runner/black.hpp"
#include "thread_pool.hpp"

template <typename Spec>
class ImplicationRelation {
   public:
    using Direction = std::pair<std::size_t, std::size_t>;

    // Folds exact copies in @p specs to one member each.
    ImplicationRelation(const std::vector<Spec>& specs,
                        SatisfiabilityChecker& checker, ImplicationOrder order)
        : m_checker(checker), m_order(order) {
        std::unordered_map<Spec, std::size_t> position_of;
        m_member_of.reserve(specs.size());
        for (const Spec& spec : specs) {
            const auto [found, added] =
                position_of.try_emplace(spec, m_distinct.size());
            if (added) {
                m_distinct.push_back(spec);
            }
            m_member_of.push_back(found->second);
        }
    }

    // Whether `specs[lhs] -> specs[rhs]` for each of @p directions, in order;
    // nullopt where the solver could not decide. A spec implies its copies
    // with no query, and a direction a word refutes is false with none. The
    // rest are asked on the pool, each distinct direction once.
    [[nodiscard]] std::vector<std::optional<bool>> implies(
        const std::vector<Direction>& directions) const {
        const std::vector<fingerprint::PackedFingerprint> prints =
            fingerprints_for(directions);
        std::vector<std::optional<bool>> out(directions.size());
        std::map<Direction, std::size_t> slot_of;
        std::vector<Direction> asked;
        std::vector<std::pair<std::size_t, std::size_t>> waiting;
        for (std::size_t idx = 0; idx < directions.size(); ++idx) {
            const Direction members{m_member_of[directions[idx].first],
                                    m_member_of[directions[idx].second]};
            if (members.first == members.second) {
                out[idx] = true;
            } else if (antichain::refutes(prints, members.first,
                                          members.second)) {
                out[idx] = false;
                ImplicationFilterStats::n_fingerprint_refuted.fetch_add(
                    1, std::memory_order_relaxed);
            } else {
                const auto [slot, added] =
                    slot_of.try_emplace(members, asked.size());
                if (added) {
                    asked.push_back(members);
                }
                waiting.emplace_back(idx, slot->second);
            }
        }
        std::vector<std::optional<bool>> verdicts(asked.size());
        run_bounded_async(
            asked.size(), dispatch_window(),
            [this, &asked](std::size_t idx) {
                return [this, members = asked[idx]] {
                    return implication_verdict(m_distinct[members.first],
                                               m_distinct[members.second],
                                               m_checker, m_order);
                };
            },
            [&verdicts](std::size_t idx, std::optional<bool> verdict) {
                verdicts[idx] = verdict;
            });
        for (const auto& [idx, slot] : waiting) {
            out[idx] = verdicts[slot];
        }
        return out;
    }

   private:
    // A fingerprint is about 1 ms of serial work per member, and a model a
    // black call, while a refutation saves one solver call. Over compare's
    // 1,670 TLSF samples against one ideal on 4 CPUs, 2 directions per
    // member, fingerprints took 1.75 s to save 963 of 3,340 queries and the
    // run went from 6.4 s to 7.6 s; a model for every member took 43.5 s.
    // Twice that break-even is the bar: fingerprints only where the
    // directions average this many per member, and a model only for a member
    // on the left of this many.
    static constexpr std::size_t k_min_directions = 4;

    // Fingerprints over every member, so a refutation may use a word any of
    // them accepts; empty where they would not pay.
    [[nodiscard]] std::vector<fingerprint::PackedFingerprint> fingerprints_for(
        const std::vector<Direction>& directions) const {
        if (directions.size() < k_min_directions * m_distinct.size()) {
            return {};
        }
        std::vector<std::size_t> n_from(m_distinct.size(), 0);
        for (const Direction& direction : directions) {
            ++n_from[m_member_of[direction.first]];
        }
        std::vector<bool> model_of(m_distinct.size(), false);
        for (std::size_t member = 0; member < n_from.size(); ++member) {
            model_of[member] = n_from[member] >= k_min_directions;
        }
        return fingerprint::prefilter::fingerprints_of(
            m_distinct, m_order, TaskPriority::Foreground, model_of);
    }

    SatisfiabilityChecker& m_checker;
    ImplicationOrder m_order;
    std::vector<Spec> m_distinct;
    std::vector<std::size_t> m_member_of;
};
