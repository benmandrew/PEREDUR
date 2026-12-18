#include "solver_calls.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace {

thread_local SolverMechanism t_mechanism = SolverMechanism::Unattributed;

using Row = std::array<std::atomic<std::size_t>, k_solver_tools>;
using Table = std::array<Row, k_solver_mechanisms>;

// Zero-initialised as statics, so no constructor runs before the first count.
Table g_calls;
Table g_cache_hits;
// Nanoseconds, so the cells add atomically without a lock.
Table g_cpu_ns;

std::atomic<std::size_t>& slot(Table& table, SolverMechanism mechanism,
                               SolverTool tool) {
    return table[static_cast<std::size_t>(mechanism)]
                [static_cast<std::size_t>(tool)];
}

}  // namespace

const char* solver_mechanism_name(SolverMechanism mechanism) {
    switch (mechanism) {
        case SolverMechanism::Unattributed:
            return "unattributed";
        case SolverMechanism::InputScreen:
            return "input_screen";
        case SolverMechanism::Breed:
            return "breed";
        case SolverMechanism::FilterVacuity:
            return "filter_vacuity";
        case SolverMechanism::FilterAssumptionVacuity:
            return "filter_assumption_vacuity";
        case SolverMechanism::FilterOther:
            return "filter_other";
        case SolverMechanism::ScoringStatus:
            return "scoring_status";
        case SolverMechanism::ScoringSemantic:
            return "scoring_semantic";
        case SolverMechanism::ScoringOther:
            return "scoring_other";
        case SolverMechanism::Selection:
            return "selection";
        case SolverMechanism::OutputGate:
            return "output_gate";
        case SolverMechanism::Climb:
            return "climb";
        case SolverMechanism::ImplicationStream:
            return "implication_stream";
        case SolverMechanism::ImplicationFilter:
            return "implication_filter";
    }
    return "unattributed";
}

const char* solver_tool_name(SolverTool tool) {
    switch (tool) {
        case SolverTool::Ltl2tgba:
            return "ltl2tgba";
        case SolverTool::Ltlfilt:
            return "ltlfilt";
        case SolverTool::Ltlsynt:
            return "ltlsynt";
        case SolverTool::ControllerCheck:
            return "controller_check";
        case SolverTool::Black:
            return "black";
        case SolverTool::Ganak:
            return "ganak";
        case SolverTool::Symgame:
            return "symgame";
        case SolverTool::GanakUnrolled:
            return "ganak_unrolled";
        case SolverTool::Breach:
            return "breach";
    }
    return "unknown";
}

// The names correctness_checks gives its per-generation rows.
SolverMechanism filter_mechanism(std::string_view name) {
    if (name == "vacuity") {
        return SolverMechanism::FilterVacuity;
    }
    if (name == "assumption-vacuity") {
        return SolverMechanism::FilterAssumptionVacuity;
    }
    return SolverMechanism::FilterOther;
}

// The names the fitness factories register their objectives under.
SolverMechanism objective_mechanism(std::string_view name) {
    if (name == "status") {
        return SolverMechanism::ScoringStatus;
    }
    if (name == "semantic") {
        return SolverMechanism::ScoringSemantic;
    }
    return SolverMechanism::ScoringOther;
}

SolverCallScope::SolverCallScope(SolverMechanism mechanism)
    : m_previous(t_mechanism) {
    t_mechanism = mechanism;
}

SolverCallScope::~SolverCallScope() { t_mechanism = m_previous; }

SolverMechanism SolverCallScope::current() { return t_mechanism; }

void SolverCallStats::record_call(SolverTool tool) {
    slot(g_calls, t_mechanism, tool).fetch_add(1, std::memory_order_relaxed);
}

void SolverCallStats::record_cache_hit(SolverTool tool) {
    slot(g_cache_hits, t_mechanism, tool)
        .fetch_add(1, std::memory_order_relaxed);
}

void SolverCallStats::record_cpu(SolverTool tool, double cpu_s) {
    if (!(cpu_s > 0.0)) {
        return;
    }
    slot(g_cpu_ns, t_mechanism, tool)
        .fetch_add(static_cast<std::size_t>(std::llround(cpu_s * 1e9)),
                   std::memory_order_relaxed);
}

std::size_t SolverCallStats::calls(SolverMechanism mechanism, SolverTool tool) {
    return slot(g_calls, mechanism, tool).load(std::memory_order_relaxed);
}

std::size_t SolverCallStats::cache_hits(SolverMechanism mechanism,
                                        SolverTool tool) {
    return slot(g_cache_hits, mechanism, tool).load(std::memory_order_relaxed);
}

double SolverCallStats::cpu_s(SolverMechanism mechanism, SolverTool tool) {
    return static_cast<double>(slot(g_cpu_ns, mechanism, tool)
                                   .load(std::memory_order_relaxed)) /
           1e9;
}
