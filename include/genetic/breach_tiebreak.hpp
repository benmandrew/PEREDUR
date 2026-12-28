#pragma once

/// @file genetic/breach_tiebreak.hpp
/// @brief Separates candidates the MRS status scores alike by how soon the
///        environment can break their guarantees
///        (`fitness.status_tiebreak = "breach"`).
///
/// The MRS fraction takes few values, so many unrealizable candidates tie on
/// it. This orders the tied ones by BreachResult::m_play, without moving any
/// two candidates whose statuses differ. Only NSGA-II's sorts read the result;
/// the stored objectives, and so every reported fitness, keep the fraction.

#include <atomic>
#include <cstddef>
#include <optional>
#include <vector>

#include "genetic/scored.hpp"

/// What the tie-break did over a run. Reported under `--diagnostics` and in
/// run.json; zero whenever the key is off.
struct BreachTiebreakStats {
    /// Sorts it was asked for.
    inline static std::atomic<std::size_t> n_sorts{0};
    /// Candidates tied on a status strictly between 0 and 1, over those sorts.
    inline static std::atomic<std::size_t> n_tied{0};
    /// Distinct queries those candidates made, over those sorts.
    inline static std::atomic<std::size_t> n_queries{0};
    /// Tied candidates left unseparated: the tool gave no answer, or the game
    /// is realizable and something else holds the status below 1.
    inline static std::atomic<std::size_t> n_undecided{0};
    inline static std::atomic<std::size_t> n_realizable{0};
};

/// A value to put in place of each status in @p statuses: the status, plus,
/// where @p play holds a value, (1 - play) of half the smallest gap between
/// two distinct values among the statuses, 0 and 1. So the order of unequal
/// statuses is kept, and among equal ones a lower play is better and an absent
/// one is as bad as a play of 1.
std::vector<double> refined_statuses(
    const std::vector<double>& statuses,
    const std::vector<std::optional<double>>& play);

/// The status column of @p population, at @p status_objective, refined by the
/// play of each candidate tied with one of another query. Runs the tool for
/// those queries on the global pool, each distinct one once.
/// Draws nothing.
template <typename Spec>
std::vector<double> breach_refined_statuses(
    const std::vector<Scored<Spec>>& population, std::size_t status_objective);
