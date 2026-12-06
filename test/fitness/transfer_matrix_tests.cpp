#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "fitness/dnf_count.hpp"
#include "fitness/exhaustive_count.hpp"
#include "fitness/model_counter.hpp"
#include "fitness/transfer_matrix.hpp"
#include "requirement.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "transfer_matrix";

// The system semantic similarity builds for a requirement compared with
// itself: the lowered formula over its own atoms.
TransferSystem transfer_system_for(const Requirement& req) {
    return build_transfer_system_from_ltl(requirement_to_ltl(req),
                                          count_joint_atoms(req, req));
}

using Trace = std::vector<std::pair<bool, bool>>;

bool satisfies_immediately(const Trace& trace) {
    return std::all_of(trace.begin(), trace.end(), [](const auto& step) {
        const auto& [trigger, response] = step;
        return !trigger || response;
    });
}

bool satisfies_next_timepoint(const Trace& trace) {
    for (std::size_t idx = 0; idx + 1 < trace.size(); ++idx) {
        if (trace[idx].first && !trace[idx + 1].second) {
            return false;
        }
    }
    return true;
}

bool satisfies_within_ticks(const Trace& trace, std::size_t ticks) {
    std::size_t countdown = 0;
    for (const auto& [trigger, response] : trace) {
        if (response) {
            countdown = 0;
            continue;
        }
        if (countdown == 0) {
            countdown = trigger ? ticks : 0;
            continue;
        }
        if (countdown == 1) {
            return false;
        }
        countdown = trigger ? ticks : countdown - 1;
    }
    return true;
}

bool satisfies_for_ticks(const Trace& trace, std::size_t ticks) {
    std::size_t countdown = 0;
    for (const auto& [trigger, response] : trace) {
        if (!response) {
            if (countdown > 0 || trigger) {
                return false;
            }
            continue;
        }
        if (trigger) {
            countdown = ticks;
            continue;
        }
        if (countdown > 0) {
            --countdown;
        }
    }
    return true;
}

// FRET: after n res = (for n !res) & (within (n+1) res) = !res at t..t+n and
// res at t+n+1, read over the finite trace: a step past its end constrains
// nothing (LTLf's weak next), so a re-trigger that will clash with a pending
// obligation only after the trace ends is no violation yet.
bool satisfies_after_ticks(const Trace& trace, std::size_t ticks) {
    for (std::size_t start = 0; start < trace.size(); ++start) {
        if (!trace[start].first) {
            continue;
        }
        const std::size_t last = std::min(start + ticks + 1, trace.size() - 1);
        for (std::size_t step = start; step <= last; ++step) {
            const bool due = step == start + ticks + 1;
            if (trace[step].second != due) {
                return false;
            }
        }
    }
    return true;
}

bool satisfies_eventually(const Trace& trace) {
    bool pending = false;
    for (const auto& [trigger, response] : trace) {
        if (trigger && !response) {
            pending = true;
        } else if (response) {
            pending = false;
        }
    }
    return !pending;
}

bool trace_satisfies_requirement(const Requirement& requirement,
                                 const Trace& trace) {
    if (trace.empty()) {
        return true;
    }
    return std::visit(
        [&trace](const auto& timing_value) {
            using T = std::decay_t<decltype(timing_value)>;
            if constexpr (std::is_same_v<T, timing::Immediately>) {
                return satisfies_immediately(trace);
            } else if constexpr (std::is_same_v<T, timing::NextTimepoint>) {
                return satisfies_next_timepoint(trace);
            } else if constexpr (std::is_same_v<T, timing::WithinTicks>) {
                return satisfies_within_ticks(trace, timing_value.m_ticks);
            } else if constexpr (std::is_same_v<T, timing::ForTicks>) {
                return satisfies_for_ticks(trace, timing_value.m_ticks);
            } else if constexpr (std::is_same_v<T, timing::AfterTicks>) {
                return satisfies_after_ticks(trace, timing_value.m_ticks);
            } else {
                return satisfies_eventually(trace);
            }
        },
        requirement.m_timing);
}

// Enumerate all 4^k traces over atoms {trigger, response} and count how many
// satisfy req according to the brute-force oracle.
Count brute_force_trace_count(const Requirement& req, std::size_t step_count) {
    Count count = 0;
    const std::size_t total = std::size_t{1} << (2U * step_count);
    for (std::size_t mask = 0; mask < total; ++mask) {
        Trace trace;
        trace.reserve(step_count);
        for (std::size_t step = 0; step < step_count; ++step) {
            trace.emplace_back(
                static_cast<bool>((mask >> (2U * step)) & 1U),
                static_cast<bool>((mask >> ((2U * step) + 1U)) & 1U));
        }
        if (trace_satisfies_requirement(req, trace)) {
            ++count;
        }
    }
    return count;
}

std::string count_to_string(Count value) {
    // A Count near the top of long double's range needs ~4932 digits, so size
    // the buffer from snprintf rather than guessing.
    const int length = std::snprintf(nullptr, 0, "%.0Lf", value);
    expect(length > 0, "count_to_string: snprintf measured the count");
    std::string digits(static_cast<std::size_t>(length), '\0');
    std::snprintf(digits.data(), digits.size() + 1, "%.0Lf", value);
    return digits;
}

void expect_exact_count(Count actual, Count expected,
                        const std::string& label) {
    if (actual != expected) {
        std::ostringstream message;
        message << label << ": expected " << count_to_string(expected)
                << " but found " << count_to_string(actual);
        fail(message.str());
    }
}

void expect_trace_counts(const TransferSystem& system,
                         const std::vector<Count>& expected_counts,
                         const std::string& label) {
    for (std::size_t index = 0; index < expected_counts.size(); ++index) {
        const std::size_t trace_length = index + 1;
        expect_exact_count(
            count_traces(system, trace_length), expected_counts[index],
            label + ": count for trace length " + std::to_string(trace_length));
    }
}

struct TransferSystemCase {
    std::string m_label;
    Requirement m_requirement;
    std::vector<Count> m_expected_trace_counts;
};

TEST(test_transfer_system_cases) {
    const std::vector<TransferSystemCase> cases = {
        {"immediately",
         Requirement(Formula("P"), Formula("Q"), timing::immediately()),
         {3, 9, 27, 81, 243}},
        {"next-timepoint",
         Requirement(Formula("P"), Formula("Q"), timing::next_timepoint()),
         {4, 12, 36, 108, 324}},
        // k=3,4 counts differ from the old bespoke automaton: SPOT's
        // G(P -> F[0..2] Q) uses standard LTL semantics with no
        // restart-on-retrigger.
        {"within-ticks (P,Q)",
         Requirement(Formula("P"), Formula("Q"), timing::within_ticks(2)),
         {4, 16, 60, 228}},
        {"within-ticks (P,P|Q)",
         Requirement(Formula("P"), Formula("P|Q"), timing::within_ticks(2)),
         {4, 16, 64, 256}},
        {"for-ticks (P,Q)",
         Requirement(Formula("P"), Formula("Q"), timing::for_ticks(2)),
         {3, 8, 20, 49}},
        {"for-ticks (P,P|Q)",
         Requirement(Formula("P"), Formula("P|Q"), timing::for_ticks(2)),
         {4, 14, 46, 148}},
    };

    for (const TransferSystemCase& test_case : cases) {
        const TransferSystem system =
            transfer_system_for(test_case.m_requirement);
        expect_trace_counts(system, test_case.m_expected_trace_counts,
                            test_case.m_label + " trace counts");
    }
}

struct TraceAcceptanceCase {
    std::string m_label;
    Requirement m_requirement;
    std::vector<std::pair<bool, bool>> m_trace;
    bool m_expected_acceptance = false;
};

TEST(test_trace_acceptance_cases) {
    const std::vector<TraceAcceptanceCase> cases = {
        {"immediately positive trace",
         Requirement(Formula("P"), Formula("Q"), timing::immediately()),
         {{false, false}, {false, true}, {true, true}, {false, false}},
         true},
        {"immediately negative trace",
         Requirement(Formula("P"), Formula("Q"), timing::immediately()),
         {{false, true}, {true, false}, {false, true}},
         false},
        {"next-timepoint positive trace",
         Requirement(Formula("P"), Formula("Q"), timing::next_timepoint()),
         {{true, false}, {false, true}, {true, true}, {false, true}},
         true},
        {"next-timepoint negative trace",
         Requirement(Formula("P"), Formula("Q"), timing::next_timepoint()),
         {{true, false}, {false, false}},
         false},
        {"within-ticks positive trace",
         Requirement(Formula("P"), Formula("Q"), timing::within_ticks(2)),
         {{true, false}, {false, false}, {false, true}},
         true},
        {"within-ticks negative trace",
         Requirement(Formula("P"), Formula("Q"), timing::within_ticks(2)),
         {{true, false}, {false, false}, {false, false}},
         false},
        {"for-ticks positive trace",
         Requirement(Formula("P"), Formula("Q"), timing::for_ticks(2)),
         {{true, true}, {false, true}, {false, true}, {false, false}},
         true},
        {"for-ticks negative trace",
         Requirement(Formula("P"), Formula("Q"), timing::for_ticks(2)),
         {{true, true}, {false, true}, {false, false}},
         false},
    };

    for (const TraceAcceptanceCase& test_case : cases) {
        const bool actual = trace_satisfies_requirement(test_case.m_requirement,
                                                        test_case.m_trace);
        expect(actual == test_case.m_expected_acceptance,
               test_case.m_label + ": oracle acceptance mismatch");
    }
}

// Cross-validates count_traces against the brute-force oracle for all timing
// variants (including after_ticks and eventually which were previously
// untested). For k=1..4 and 2 atoms, the oracle enumerates 4^k traces.
// within-ticks/for-ticks are excluded: the oracle's restart-on-retrigger
// semantics diverge from SPOT's actual LTL automaton at k>=3 (see the comment
// on within-ticks/for-ticks in test_transfer_system_cases), so they are
// instead covered there via hardcoded expected counts.
TEST(test_transfer_system_vs_oracle) {
    const std::vector<std::pair<std::string, Requirement>> cases = {
        {"immediately",
         Requirement(Formula("P"), Formula("Q"), timing::immediately())},
        {"next-timepoint",
         Requirement(Formula("P"), Formula("Q"), timing::next_timepoint())},
        {"after-ticks",
         Requirement(Formula("P"), Formula("Q"), timing::after_ticks(1))},
        {"eventually",
         Requirement(Formula("P"), Formula("Q"), timing::eventually())},
    };
    for (const auto& [label, req] : cases) {
        const TransferSystem system = transfer_system_for(req);
        for (std::size_t k = 1; k <= 4; ++k) {
            expect_exact_count(count_traces(system, k),
                               brute_force_trace_count(req, k),
                               label + " k=" + std::to_string(k));
        }
    }
}

TEST(test_count_traces_formula) {
    CountMatrix weighted(2, 2);
    weighted << 1, 2, 3, 4;

    CountVector accepting(2);
    accepting << 3, 7;  // Every transition accepts.
    const TransferSystem system{weighted, accepting};

    // e_0 . T^(k-1) . a, and none at k = 0, LTLf having no empty trace.
    const std::vector<Count> expected = {0, 3, 17};
    for (std::size_t k = 0; k < expected.size(); ++k) {
        expect(count_traces(system, k) == expected[k],
               "start-state trace count for k=" + std::to_string(k));
    }
}

// A trace over two atoms {p, q}, one valuation per step.
using AtomTrace = std::vector<std::array<bool, 2>>;

// Enumerates the 2^(n k) traces over the first n_atoms of {p, q} and counts
// those the predicate accepts.
template <typename Predicate>
Count brute_force_count(std::size_t n_atoms, std::size_t step_count,
                        Predicate accepts) {
    Count count = 0;
    const std::size_t total = std::size_t{1} << (n_atoms * step_count);
    for (std::size_t mask = 0; mask < total; ++mask) {
        AtomTrace trace(step_count, {false, false});
        for (std::size_t step = 0; step < step_count; ++step) {
            for (std::size_t atom = 0; atom < n_atoms; ++atom) {
                trace[step][atom] =
                    ((mask >> ((n_atoms * step) + atom)) & 1U) != 0U;
            }
        }
        if (accepts(trace)) {
            ++count;
        }
    }
    return count;
}

// G F a over a finite trace: every step has an a at or after it.
bool always_eventually(const AtomTrace& trace, std::size_t atom) {
    for (std::size_t start = 0; start < trace.size(); ++start) {
        bool seen = false;
        for (std::size_t step = start; step < trace.size(); ++step) {
            seen = seen || trace[step][atom];
        }
        if (!seen) {
            return false;
        }
    }
    return true;
}

// F G p has no deterministic Buchi automaton, and `ltl2tgba -D` answered it
// with a nondeterministic one, over which the count summed runs: 15 at k = 4
// over {p}, where 8 traces satisfy it. Counted on the literal reading, some
// step from which p holds to the end of the trace.
TEST(test_count_traces_counts_traces_not_runs) {
    const auto eventually_always_p = [](const AtomTrace& trace) {
        for (std::size_t start = 0; start < trace.size(); ++start) {
            bool holds = true;
            for (std::size_t step = start; step < trace.size(); ++step) {
                holds = holds && trace[step][0];
            }
            if (holds) {
                return true;
            }
        }
        return false;
    };
    for (std::size_t n_atoms = 1; n_atoms <= 2; ++n_atoms) {
        const TransferSystem system =
            build_transfer_system_from_ltl("F G p", n_atoms);
        for (std::size_t k = 1; k <= 6; ++k) {
            expect_exact_count(
                count_traces(system, k),
                brute_force_count(n_atoms, k, eventually_always_p),
                "F G p over " + std::to_string(n_atoms) +
                    " atom(s), k=" + std::to_string(k));
        }
    }
}

// A conjunction counts at most either conjunct. Counting the prefixes that end
// in an accepting state broke this wherever the conjunction's automaton put
// its marks elsewhere: the degeneralised automaton for G F p & G F q counted
// 192 traces at k = 4 against 128 for G F p alone.
TEST(test_conjunction_counts_at_most_either_conjunct) {
    const TransferSystem gf_p = build_transfer_system_from_ltl("G F p", 2);
    const TransferSystem gf_q = build_transfer_system_from_ltl("G F q", 2);
    const TransferSystem both =
        build_transfer_system_from_ltl("(G F p) & (G F q)", 2);
    const auto p_recurs = [](const AtomTrace& trace) {
        return always_eventually(trace, 0);
    };
    const auto both_recur = [](const AtomTrace& trace) {
        return always_eventually(trace, 0) && always_eventually(trace, 1);
    };
    for (std::size_t k = 1; k <= 6; ++k) {
        const std::string bound = " k=" + std::to_string(k);
        const Count count_p = count_traces(gf_p, k);
        const Count count_q = count_traces(gf_q, k);
        const Count count_both = count_traces(both, k);
        expect_exact_count(count_p, brute_force_count(2, k, p_recurs),
                           "G F p" + bound);
        expect_exact_count(count_both, brute_force_count(2, k, both_recur),
                           "G F p & G F q" + bound);
        expect(count_both <= count_p && count_both <= count_q,
               "the conjunction should count at most either conjunct" + bound);
    }
}

// build_transfer_system_from_ltl weights each edge by
// ganak_models(guard) * 2^(n_total_atoms - n_mentioned), so a single-state
// automaton with self-loop weight W counts exactly W^k traces. Every case below
// asserts a value past 2^128, i.e. one that a 128-bit Count could not hold --
// which is the regime the long double Count exists for, and the one the rest of
// this file (expected counts of 3 and 17) never reaches.
Count exact_power_of_two(int exponent) {
    return std::ldexp(Count{1}, exponent);
}

Count power_of_three(std::size_t exponent) {
    Count result = 1;
    for (std::size_t step = 0; step < exponent; ++step) {
        result *= Count{3};
    }
    return result;
}

TEST(test_count_traces_beyond_128_bits) {
    struct WideCase {
        std::string m_ltl;
        std::size_t m_n_atoms = 0;
        std::size_t m_step_count = 0;
        Count m_expected = 0;
    };
    const std::vector<WideCase> cases = {
        // A tautology mentions no atoms, so every one of the N is free and the
        // "t" self-loop weighs 2^N. Powers of two are bit-exact in long double
        // at any magnitude (mantissa 1.0, exponent e), so these comparisons are
        // exact.
        {"1", 10, 20, exact_power_of_two(200)},
        {"1", 32, 100, exact_power_of_two(3200)},
        // Deliberately near long double's 2^16384 ceiling.
        {"1", 50, 300, exact_power_of_two(15000)},
        // Drives ganak and the HOA label parse with ten genuinely mentioned
        // atoms, while keeping the oracle exact: the guard has a single model
        // over them, so the self-loop weighs 2^(20-10).
        {"G(a0 & a1 & a2 & a3 & a4 & a5 & a6 & a7 & a8 & a9)", 20, 30,
         exact_power_of_two(10 * 30)},
        // The strongest case: three of the four (a, b) valuations satisfy the
        // guard, so the self-loop weighs 3 * 2^8 and the count is
        // 3^k * 2^(8k) -- mantissa exactness and exponent range at once, where
        // the 2^160 factor alone already overflows 128 bits. k stays <= 40 so
        // that 3^k remains under 2^64 and is therefore still exact in long
        // double's 64-bit mantissa.
        {"G(a | b)", 10, 20, power_of_three(20) * exact_power_of_two(8 * 20)},
    };
    for (const WideCase& wide : cases) {
        // Where long double is only a double (arm64), 2^1024 is the ceiling and
        // the deep cases' expected counts are already infinite.
        if (!std::isfinite(wide.m_expected)) {
            continue;
        }
        const TransferSystem system =
            build_transfer_system_from_ltl(wide.m_ltl, wide.m_n_atoms);
        expect_exact_count(
            count_traces(system, wide.m_step_count), wide.m_expected,
            wide.m_ltl + " over " + std::to_string(wide.m_n_atoms) +
                " atoms at k=" + std::to_string(wide.m_step_count));
    }
}

// Now that Count is floating-point, overflow is reported by an isfinite check
// rather than a carry flag. Past the ceiling it must still be reported, not
// silently saturated to a finite maximum.
TEST(test_count_overflow_detected_at_ceiling) {
    Count result = 0;
    expect(
        count_mul_overflow(std::numeric_limits<Count>::max(), Count{2}, result),
        "count_mul_overflow: max * 2 must report overflow");
    expect(!std::isfinite(result),
           "count_mul_overflow: an overflowing product must not stay finite");
}

// Checked against hand-counted truth tables rather than against a second
// implementation, the whole claim of this counter being that it enumerates.
TEST(test_exhaustive_count_small_cases) {
    struct Case {
        std::string m_formula;
        Count m_models;
    };
    const std::vector<Case> cases = {
        {"(a)", 1},
        {"(!a)", 1},
        {"(a) & (b)", 1},
        {"(a) | (b)", 3},
        {"(a) -> (b)", 3},
        {"(a) <-> (b)", 2},
        {"(a) & (!a)", 0},
        {"(a) | (!a)", 2},
        {"((a) & (b)) | ((!a) & (c))", 4},
        // Seven atoms is the first width whose truth table does not fit one
        // machine word, and thirteen is the first that needs more than a
        // cache line of them; both are inside the 12-atom widest guard
        // measured, so the word-boundary arithmetic is what these pin.
        {"(a) | (b) | (c) | (d) | (e) | (f) | (g)", 127},
        {"(a) & (b) & (c) & (d) & (e) & (f) & (g) & (h) & (i) & (j) & (k) & "
         "(l) & (m)",
         1},
    };
    for (const Case& one : cases) {
        const std::optional<Count> models =
            count_models_exhaustively(one.m_formula);
        expect(models.has_value(),
               "exhaustive-count: declined " + one.m_formula);
        expect(models.value_or(-1) == one.m_models,
               "exhaustive-count: wrong model count for " + one.m_formula);
    }
}

// A guard label from ltl2tgba can be a flat disjunction over 100,000 nodes
// deep. Counting one over few atoms must neither overflow the stack nor build
// a subformula per node; on a 256 KiB stack the old recursive walk failed at a
// small fraction of this depth.
TEST(test_exhaustive_count_survives_deep_guard) {
    std::string deep = "(a0)";
    for (std::size_t index = 1; index <= 200000; ++index) {
        deep += " | (a" + std::to_string(index % 12) + ")";
    }
    run_on_small_stack(std::size_t{256} * 1024, [&deep] {
        const std::optional<Count> models = count_models_exhaustively(deep);
        expect(models.has_value(), "exhaustive-count: declined a deep guard");
        expect(models.value_or(-1) == 4095,  // 2^12 - 1
               "exhaustive-count: wrong model count for a deep guard");
    });
}

// The three shapes it must hand back to the model counter rather than answer
// itself. A wrong answer here is silent, the caller having no way to tell a
// declined count from a refused one.
TEST(test_exhaustive_count_declines_what_it_cannot_answer) {
    expect(!count_models_exhaustively("G((a))").has_value(),
           "exhaustive-count: answered a temporal formula");
    expect(!count_models_exhaustively("(a) U (b)").has_value(),
           "exhaustive-count: answered a temporal formula");
    expect(!count_models_exhaustively("(a) &").has_value(),
           "exhaustive-count: answered a string it cannot parse");
    std::string wide = "(a0)";
    for (std::size_t index = 1; index <= k_exhaustive_count_max_atoms;
         ++index) {
        wide += " & (a" + std::to_string(index) + ")";
    }
    expect(!count_models_exhaustively(wide).has_value(),
           "exhaustive-count: answered a formula past the width cap");
}

#ifdef __SIZEOF_INT128__
// The cases above all stay exact: powers of two are bit-exact at any exponent,
// and the 3^k factor was kept under 2^64. This one deliberately pushes the
// count's non-power-of-two part past the 64-bit mantissa so it is genuinely
// rounded -- the trade the float Count makes -- and pins that the rounding is
// faithful (correct to a few ulps), not garbage. The exact reference is 3^70
// held in unsigned __int128, the very width the count no longer uses; the test
// compiles out where that width is unavailable, since the exactness bound is
// x86-specific anyway.
// Counts a DIMACS CNF's models by enumeration, standing in for ganak.
Count count_cnf_by_enumeration(const std::string& dimacs) {
    std::istringstream stream(dimacs);
    std::string word;
    std::size_t n_variables = 0;
    std::size_t n_clauses = 0;
    stream >> word >> word >> n_variables >> n_clauses;
    std::vector<std::vector<int>> clauses(n_clauses);
    for (std::vector<int>& clause : clauses) {
        int literal = 0;
        while (stream >> literal && literal != 0) {
            clause.push_back(literal);
        }
    }
    Count models = 0;
    for (std::uint64_t bits = 0; bits < (std::uint64_t{1} << n_variables);
         ++bits) {
        const auto holds = [bits](int literal) {
            const bool value =
                ((bits >> static_cast<unsigned>(std::abs(literal) - 1)) & 1U) !=
                0;
            return literal > 0 ? value : !value;
        };
        models += std::all_of(clauses.begin(), clauses.end(),
                              [&holds](const std::vector<int>& clause) {
                                  return std::any_of(clause.begin(),
                                                     clause.end(), holds);
                              })
                      ? 1
                      : 0;
    }
    return models;
}

// Renders a HOA label over AP indices as the formula count_guard_models
// would build from it, naming AP i `a<i>`.
std::string dnf_label_formula(const std::string& label) {
    std::string formula;
    for (std::size_t pos = 0; pos < label.size(); ++pos) {
        if (std::isdigit(static_cast<unsigned char>(label[pos])) == 0) {
            formula += label[pos];
            continue;
        }
        std::size_t end = pos;
        while (end < label.size() &&
               std::isdigit(static_cast<unsigned char>(label[end])) != 0) {
            ++end;
        }
        formula += "(a" + label.substr(pos, end - pos) + ")";
        pos = end - 1;
    }
    return formula;
}

TEST(test_dnf_label_counts_match_enumeration) {
    const std::vector<std::string> labels = {
        "0",
        "!0",
        "0&!1 | !0&1",
        "0&1&2 | 0&1&!2 | !0&!1&2",
        "0 | 1&2 | !0&!2",
        "0&!0 | 1",
        "0&!0",
        "0&0&1 | 1&0",
        "3&!1 | !3&2 | 1&2&3",
        " !0 & 1 | 2 ",
    };
    std::size_t n_cnf_calls = 0;
    const auto count_cnf = [&n_cnf_calls](const std::string& dimacs) {
        ++n_cnf_calls;
        return count_cnf_by_enumeration(dimacs);
    };
    for (const std::string& label : labels) {
        const std::optional<Count> exhaustive =
            count_models_exhaustively(dnf_label_formula(label));
        expect(exhaustive.has_value(), "enumeration should accept " + label);
        // A limit of 0 stops the split count at its first split, so the
        // label goes to the CNF counter; the default splits all of these.
        for (const std::size_t limit :
             {std::size_t{0}, k_dnf_split_work_limit}) {
            const std::optional<Count> dnf =
                count_dnf_label(label, count_cnf, limit);
            expect(dnf.has_value(), "dnf count should accept " + label);
            if (dnf && exhaustive) {
                expect(*dnf == *exhaustive,
                       "dnf count of " + label + " should match enumeration");
            }
        }
    }
    expect(n_cnf_calls > 0, "a zero limit should reach the CNF counter");
}

TEST(test_dnf_label_splits_without_the_counter) {
    const auto no_counter = [](const std::string&) -> Count {
        fail("a split label should not reach the CNF counter");
        return 0;
    };
    // Every cube names all three APs, so each is one assignment.
    const std::optional<Count> minterms =
        count_dnf_label("0&1&2 | !0&1&2 | 0&!1&!2 | 2&1&0", no_counter);
    expect(minterms.has_value() && *minterms == 3,
           "three distinct minterms should count 3");
    // 0&1 covers 110 and 111 (APs 2, 1, 0), 1&2 covers 011 and 111, and
    // !0&!1&!2 covers 000: four distinct assignments.
    const std::optional<Count> overlapping =
        count_dnf_label("0&1 | 1&2 | !0&!1&!2", no_counter);
    expect(overlapping.has_value() && *overlapping == 4,
           "overlapping cubes should count each assignment once");
}

TEST(test_dnf_label_counts_a_wide_product_label) {
    // Six groups of four APs, each group at most one AP true: 5 patterns per
    // group, so 5^6 = 15,625 minterms over 24 APs, too wide to enumerate.
    std::string label;
    std::size_t n_cubes = 0;
    const auto group_pattern = [](std::size_t group, std::size_t pattern) {
        std::string cube;
        for (std::size_t bit = 0; bit < 4; ++bit) {
            cube += (cube.empty() ? "" : "&");
            cube += (bit + 1 == pattern ? "" : "!");
            cube += std::to_string((group * 4) + bit);
        }
        return cube;
    };
    std::vector<std::size_t> choice(6, 0);
    while (true) {
        std::string cube;
        for (std::size_t group = 0; group < 6; ++group) {
            cube += (cube.empty() ? "" : "&");
            cube += group_pattern(group, choice[group]);
        }
        label += (label.empty() ? "" : " | ") + cube;
        ++n_cubes;
        std::size_t group = 0;
        while (group < 6 && ++choice[group] == 5) {
            choice[group] = 0;
            ++group;
        }
        if (group == 6) {
            break;
        }
    }
    expect(n_cubes == 15625, "the product label should list 5^6 cubes");
    const std::optional<Count> count =
        count_dnf_label(label, [](const std::string&) -> Count {
            fail("a product label should not reach the CNF counter");
            return 0;
        });
    expect(count.has_value() && *count == 15625,
           "a product of six five-pattern groups should count 15,625");
}

TEST(test_dnf_label_declines_other_labels) {
    const auto count_cnf = [](const std::string&) -> Count { return 0; };
    for (const char* label :
         {"(0 | 1) & 2", "t", "f", "0 | t", "0 &", "| 1", "a&1", "!!0"}) {
        expect(!count_dnf_label(label, count_cnf).has_value(),
               std::string("dnf count should decline ") + label);
    }
}

TEST(test_count_traces_rounds_faithfully_above_64_bits) {
    const std::size_t step_count = 70;  // 6^70 = 3^70 * 2^70; 3^70 ~ 2^111
    const std::size_t n_atoms = 3;      // G(a|b): self-loop weight 3 * 2^(3-2)
    const TransferSystem system =
        build_transfer_system_from_ltl("G(a | b)", n_atoms);

    // __extension__ silences -Wpedantic's "ISO C++ does not support __int128":
    // the reference value is deliberately held in that wider type (see above).
    __extension__ unsigned __int128 exact_three_pow = 1;
    for (std::size_t step = 0; step < step_count; ++step) {
        exact_three_pow *= 3U;
    }
    // count = weight^k = 3^k * 2^((n_atoms - 2) * k); the 2^70 scale is exact.
    const int scale_exponent = static_cast<int>((n_atoms - 2) * step_count);
    const Count reference = static_cast<Count>(exact_three_pow) *
                            exact_power_of_two(scale_exponent);

    const Count actual = count_traces(system, step_count);
    expect(
        actual > exact_power_of_two(64),
        "precondition: the count must exceed 2^64 for rounding to be in play");
    const Count relative_error = std::fabs(actual - reference) / reference;
    // About 1e-16 for x87's 64-bit mantissa, scaled for a narrower one.
    expect(relative_error < 1024 * std::numeric_limits<Count>::epsilon(),
           "count_traces: a count past 2^64 must round faithfully (relative "
           "error " +
               std::to_string(static_cast<double>(relative_error)) + ")");
}
#endif

// A formula mode's atoms reach the automaton one by one, so the count must
// take them one by one. Counting the mode's spelling as a single atom leaves
// n_mentioned above n_total_atoms, and count_guard_models asserts.
TEST(test_formula_mode_atoms_are_counted) {
    const Requirement req(Formula("c"), Formula("x"), timing::always(),
                          ConditionType::Continual, /*weakenable=*/true,
                          /*removed=*/false,
                          Scope{ScopeKind::In, canonical_mode("p & q")});
    expect(count_joint_atoms(req, req) == 4,
           "count_joint_atoms: c, x, p and q make four atoms, got " +
               std::to_string(count_joint_atoms(req, req)));
    const std::size_t steps = 3;
    const Count traces = count_traces(transfer_system_for(req), steps);
    expect(std::isfinite(traces) && traces > 0 &&
               traces < exact_power_of_two(4 * static_cast<int>(steps)),
           "count_traces: a formula-mode requirement must count some, not "
           "all, traces over its four atoms");
}

}  // namespace
