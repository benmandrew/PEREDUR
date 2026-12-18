#include "genetic/breach_tiebreak.hpp"

#include <algorithm>
#include <cassert>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bounded_async.hpp"
#include "psp/ordered_language.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "runner/breach.hpp"
#include "runner/spot_internal.hpp"
#include "runner/symbolic.hpp"
#include "thread_pool.hpp"
#include "tlsf/specification.hpp"

namespace {

BreachQuery query_of(const Specification& spec) {
    return {spec.to_ltl(), spec.guarantee_ltl(), environment_signals(spec),
            spec.m_out_atoms,
            symbolic::breach_conjuncts(spot_internal::fretish_sides_of(spec))};
}

BreachQuery query_of(const tlsf::Specification& spec) {
    return {spec.to_game_ltl(), spec.guarantee_game_ltl(), spec.m_inputs,
            spec.m_outputs,
            symbolic::breach_conjuncts(tlsf::specification_sides(spec))};
}

BreachQuery query_of(const psp::Specification& spec) {
    return {spec.to_ltl(), spec.guarantee_ltl(), spec.m_in_atoms,
            spec.m_out_atoms,
            symbolic::breach_conjuncts(psp::specification_sides(spec))};
}

// One distinct query, and the members of the population that make it.
struct Asked {
    BreachQuery m_query;
    std::vector<std::size_t> m_members;
};

}  // namespace

std::vector<double> refined_statuses(
    const std::vector<double>& statuses,
    const std::vector<std::optional<double>>& play) {
    assert(statuses.size() == play.size());
    std::vector<double> levels = statuses;
    levels.push_back(0.0);
    levels.push_back(1.0);
    std::sort(levels.begin(), levels.end());
    double gap = 1.0;
    for (std::size_t i = 1; i < levels.size(); ++i) {
        if (levels[i] > levels[i - 1]) {
            gap = std::min(gap, levels[i] - levels[i - 1]);
        }
    }
    std::vector<double> refined = statuses;
    for (std::size_t i = 0; i < refined.size(); ++i) {
        if (const std::optional<double>& value = play[i]) {
            refined[i] += gap / 2 * (1.0 - *value);
        }
    }
    return refined;
}

template <typename Spec>
std::vector<double> breach_refined_statuses(
    const std::vector<Scored<Spec>>& population, std::size_t status_objective) {
    BreachTiebreakStats::n_sorts++;
    std::vector<double> statuses;
    statuses.reserve(population.size());
    std::map<double, std::vector<std::size_t>> levels;
    for (std::size_t i = 0; i < population.size(); ++i) {
        const double status = population[i].objectives.at(status_objective);
        statuses.push_back(status);
        if (status > 0.0 && status < 1.0) {
            levels[status].push_back(i);
        }
    }

    // Lowering a specification costs more than finding it alone on its level,
    // so only the levels with several members are lowered.
    std::vector<Asked> asked;
    for (const auto& [status, members] : levels) {
        if (members.size() < 2) {
            continue;
        }
        const std::size_t first = asked.size();
        std::unordered_map<std::string, std::size_t> seen;
        for (const std::size_t member : members) {
            BreachQuery query = query_of(population[member].specification);
            const auto [entry, is_new] =
                seen.emplace(breach_key(query), asked.size());
            if (is_new) {
                asked.push_back({std::move(query), {}});
            }
            asked[entry->second].m_members.push_back(member);
        }
        // One query alone on its level separates nothing.
        if (asked.size() == first + 1) {
            asked.pop_back();
            continue;
        }
        BreachTiebreakStats::n_tied += members.size();
    }
    BreachTiebreakStats::n_queries += asked.size();

    std::vector<std::optional<double>> play(population.size());
    run_bounded_async(
        asked.size(), dispatch_window(),
        [&asked](std::size_t item) {
            return [&query = asked[item].m_query] { return run_breach(query); };
        },
        [&](std::size_t item, const std::optional<BreachResult>& answer) {
            const Asked& each = asked[item];
            if (!answer.has_value()) {
                BreachTiebreakStats::n_undecided += each.m_members.size();
                return;
            }
            // The walk counts a realizable but ill-separated specification as
            // refused. Its play is 0, which would rank winning by breaking
            // one's own assumptions above every honest candidate.
            if (answer->m_realizable) {
                BreachTiebreakStats::n_realizable += each.m_members.size();
                return;
            }
            for (const std::size_t member : each.m_members) {
                play[member] = answer->m_play;
            }
        });
    return refined_statuses(statuses, play);
}

template std::vector<double> breach_refined_statuses(
    const std::vector<Scored<Specification>>&, std::size_t);
template std::vector<double> breach_refined_statuses(
    const std::vector<Scored<tlsf::Specification>>&, std::size_t);
template std::vector<double> breach_refined_statuses(
    const std::vector<Scored<psp::Specification>>&, std::size_t);
