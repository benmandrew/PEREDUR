#pragma once

/// @file model_counter.hpp
/// @brief Trace counting over a weighted automaton: counts the number
///        of valid bounded traces in a requirement automaton.

#include <cstddef>

#include "fitness/transfer_matrix.hpp"

/// Counts the traces of length exactly k that satisfy a formula read over
/// finite traces (LTLf, with a weak next: `X p` holds at a trace's last step).
///
/// This is the one meaning a length-k count has on every path. A trace of
/// length k is a sequence of k valuations, and it is counted when the formula
/// holds on it as a whole finite trace: a safety obligation not yet violated
/// and every eventuality already met. Because a finite trace satisfies a
/// conjunction only when it satisfies both conjuncts, the count of a
/// conjunction is at most either conjunct's count at every k, whatever the
/// formulas' horizons. A count of length-k prefixes of the formula's infinite
/// models would also have that property, but it counts every liveness formula
/// such as `G F p` as true.
///
/// The automaton is the deterministic one ltlf2dfa builds, so each trace has
/// one run and a count of runs is a count of traces. With T the weighted
/// transition matrix and a @c TransferSystem::m_accepting_weights, the count
/// is e_0^T * T^(k-1) * a for k >= 1, where e_0 selects state 0 -- the
/// initial state, which build_transfer_system_from_hoa permutes there. It is 0
/// for k = 0, LTLf having no empty trace. The product is formed by stepping
/// the vector e_0^T over the edges k-1 times, in O(k * edges) time and
/// O(states) memory, without building T.
///
/// This is the core model-counting operation used in semantic similarity
/// computation.
///
/// @param system The automaton (TransferSystem) to count traces in
/// @param step_count The trace length k
/// @return The number of satisfying traces of length exactly k
Count count_traces(const TransferSystem& system, std::size_t step_count);
