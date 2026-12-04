#include "psp/filter.hpp"

#include <algorithm>
#include <atomic>
#include <optional>
#include <string>
#include <vector>

#include "filter/implication.hpp"
#include "filter/implication_check.hpp"
#include "psp/implication.hpp"

namespace psp {

std::optional<bool> spec_implies(const Specification& from,
                                 const Specification& dest,
                                 SatisfiabilityChecker& checker) {
    if (from == dest) {
        return true;
    }
    const std::optional<Specification> residual =
        residual_destination(from, dest);
    if (residual.has_value() &&
        std::none_of(residual->m_guarantees.begin(),
                     residual->m_guarantees.end(),
                     [](const Requirement& req) { return !req.m_removed; })) {
        ImplicationFilterStats::n_residual_settled.fetch_add(
            1, std::memory_order_relaxed);
        return true;
    }
    if (residual.has_value()) {
        ImplicationFilterStats::n_residual_queries.fetch_add(
            1, std::memory_order_relaxed);
    }
    const Specification& target = residual.has_value() ? *residual : dest;
    const std::optional<bool> sat = implication_query(
        checker, "(" + from.to_ltl() + ") & !(" + target.to_ltl() + ")");
    if (!sat.has_value()) {
        ImplicationFilterStats::n_timeouts.fetch_add(1,
                                                     std::memory_order_relaxed);
        return std::nullopt;
    }
    return !*sat;
}

std::optional<bool> spec_implies(const Specification& from,
                                 const Specification& dest,
                                 SatisfiabilityChecker& checker,
                                 ImplicationOrder order) {
    if (order == ImplicationOrder::Implication) {
        return spec_implies(from, dest, checker);
    }
    if (from == dest) {
        return true;
    }
    bool dropped = false;
    const std::vector<std::string> open_assumptions =
        uncovered_lowerings(from.m_assumptions, dest.m_assumptions, dropped);
    const std::vector<std::string> open_guarantees =
        uncovered_lowerings(dest.m_guarantees, from.m_guarantees, dropped);
    if (open_assumptions.empty() && open_guarantees.empty()) {
        ImplicationFilterStats::n_residual_settled.fetch_add(
            1, std::memory_order_relaxed);
        return true;
    }
    if (dropped) {
        ImplicationFilterStats::n_residual_queries.fetch_add(
            1, std::memory_order_relaxed);
    }
    std::vector<SideImplication> sides;
    if (!open_assumptions.empty()) {
        sides.push_back(
            {dest.assumption_ltl(), side_conjunction(open_assumptions)});
    }
    if (!open_guarantees.empty()) {
        sides.push_back(
            {from.guarantee_ltl(), side_conjunction(open_guarantees)});
    }
    return sides_imply(checker, sides);
}

bool has_guarantee_valid_under_assumptions(const Specification& spec,
                                           SatisfiabilityChecker& checker) {
    const bool any_assumption =
        std::any_of(spec.m_assumptions.begin(), spec.m_assumptions.end(),
                    [](const Requirement& req) { return !req.m_removed; });
    if (!any_assumption) {
        return false;
    }
    const std::string assumptions = spec.assumption_ltl();
    for (const Requirement& req : spec.m_guarantees) {
        if (req.m_removed) {
            continue;
        }
        const std::optional<bool> falsifiable = checker.check_satisfiability(
            "(" + assumptions + ") & !(" + req.m_ltl + ")");
        if (!falsifiable.value_or(true)) {
            return true;
        }
    }
    return false;
}

bool has_valid_guarantee(const Specification& spec,
                         SatisfiabilityChecker& checker) {
    for (const Requirement& req : spec.m_guarantees) {
        if (req.m_removed) {
            continue;
        }
        const std::optional<bool> falsifiable =
            checker.check_satisfiability("!(" + req.m_ltl + ")");
        if (!falsifiable.value_or(true)) {
            return true;
        }
    }
    return false;
}

}  // namespace psp
