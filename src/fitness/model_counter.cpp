#include "fitness/model_counter.hpp"

#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

#include "profile.hpp"

namespace {

Count checked_add(Count lhs, Count rhs) {
    Count result = 0;
    [[maybe_unused]] const bool overflow = count_add_overflow(lhs, rhs, result);
    assert(!overflow);
    return result;
}

Count checked_mul(Count lhs, Count rhs) {
    Count result = 0;
    [[maybe_unused]] const bool overflow = count_mul_overflow(lhs, rhs, result);
    assert(!overflow);
    return result;
}

}  // namespace

Count count_traces(const TransferSystem& system, std::size_t step_count) {
    PEREDUR_PROFILE_SCOPE("count/count_traces");
    assert(system.m_n_states != 0);
    assert(system.m_accepting_weights.size() == system.m_n_states);
    if (step_count == 0) {
        return 0;  // LTLf has no empty trace.
    }
    // reach[s] is the number of traces of the current length that end in s.
    std::vector<Count> reach(system.m_n_states, 0);
    std::vector<Count> next(system.m_n_states, 0);
    reach[0] = 1;
    for (std::size_t step = 1; step < step_count; ++step) {
        std::fill(next.begin(), next.end(), 0);
        for (const TransferEdge& edge : system.m_edges) {
            const Count from = reach[edge.m_from];
            if (from == 0) {
                continue;
            }
            next[edge.m_to] =
                checked_add(next[edge.m_to], checked_mul(from, edge.m_weight));
        }
        reach.swap(next);
    }
    Count total = 0;
    for (std::size_t state = 0; state < system.m_n_states; ++state) {
        if (reach[state] != 0 && system.m_accepting_weights[state] != 0) {
            total = checked_add(
                total,
                checked_mul(reach[state], system.m_accepting_weights[state]));
        }
    }
    return total;
}
