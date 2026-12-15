#include <chrono>
#include <cstddef>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fitness/trace_counter.hpp"
#include "prop_formula.hpp"
#include "runner/spot.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "trace_counter";

using Trace = std::vector<std::vector<bool>>;  // [position][atom]

bool holds(const Formula::Subtree& node, const Trace& trace, std::size_t pos,
           const std::map<std::string, std::size_t>& atoms);

// The binary temporal operators from @p pos on. U and W: the right operand
// holds at some position and the left at every one before it (W also holds
// when the left holds to the end). R: the right operand holds up to and
// including the first position where the left holds, or to the end.
bool binary_temporal(const Formula::Subtree& node, const Trace& trace,
                     std::size_t pos,
                     const std::map<std::string, std::size_t>& atoms) {
    const bool release = node.kind() == Formula::Kind::Release;
    for (std::size_t later = pos; later < trace.size(); ++later) {
        if (holds(node.right(), trace, later, atoms) != release) {
            return !release;
        }
        if (holds(node.left(), trace, later, atoms) == release) {
            return release;
        }
    }
    return node.kind() != Formula::Kind::Until;
}

// LTLf over a finite trace, read off the definitions rather than the
// unrolling's recurrences: X is weak, and every quantifier ranges over the
// positions left in the trace.
bool holds(const Formula::Subtree& node, const Trace& trace, std::size_t pos,
           const std::map<std::string, std::size_t>& atoms) {
    const auto sub_at = [&](const Formula::Subtree& sub, std::size_t later) {
        return holds(sub, trace, later, atoms);
    };
    const auto from_here = [&](bool want) {
        for (std::size_t later = pos; later < trace.size(); ++later) {
            if (sub_at(node.child(), later) == want) {
                return true;
            }
        }
        return false;
    };
    switch (node.kind()) {
        case Formula::Kind::Atom: {
            const std::string& name = *node.atom_name();
            if (name == "true" || name == "false") {
                return name == "true";
            }
            return static_cast<bool>(trace[pos][atoms.at(name)]);
        }
        case Formula::Kind::Not:
            return !sub_at(node.child(), pos);
        case Formula::Kind::And:
            return sub_at(node.left(), pos) && sub_at(node.right(), pos);
        case Formula::Kind::Or:
            return sub_at(node.left(), pos) || sub_at(node.right(), pos);
        case Formula::Kind::Implies:
            return !sub_at(node.left(), pos) || sub_at(node.right(), pos);
        case Formula::Kind::Iff:
            return sub_at(node.left(), pos) == sub_at(node.right(), pos);
        case Formula::Kind::Next:
            return pos + 1 >= trace.size() || sub_at(node.child(), pos + 1);
        case Formula::Kind::Eventually:
            return from_here(true);
        case Formula::Kind::Globally:
            return !from_here(false);
        case Formula::Kind::Until:
        case Formula::Kind::WeakUntil:
        case Formula::Kind::Release:
            return binary_temporal(node, trace, pos, atoms);
    }
    return false;
}

// The length-k traces over the formula's atoms and n_free more that satisfy
// it, by enumeration.
Count brute_force_count(const std::string& ltl, std::size_t n_free,
                        std::size_t n_steps) {
    if (n_steps == 0) {
        return 0;
    }
    const Formula formula(ltl);
    std::map<std::string, std::size_t> atoms;
    formula.visit_post_order([&](Formula::Kind, const std::string* name) {
        if (name != nullptr && *name != "true" && *name != "false") {
            atoms.emplace(*name, atoms.size());
        }
    });
    const std::size_t n_atoms = atoms.size();
    const std::size_t bits = n_atoms * n_steps;
    Count count = 0;
    for (std::size_t word = 0; word < (std::size_t{1} << bits); ++word) {
        Trace trace(n_steps, std::vector<bool>(n_atoms, false));
        for (std::size_t pos = 0; pos < n_steps; ++pos) {
            for (std::size_t atom = 0; atom < n_atoms; ++atom) {
                trace[pos][atom] =
                    ((word >> ((pos * n_atoms) + atom)) & 1U) != 0;
            }
        }
        if (holds(formula.root(), trace, 0, atoms)) {
            count += 1;
        }
    }
    for (std::size_t bit = 0; bit < n_free * n_steps; ++bit) {
        count *= 2;
    }
    return count;
}

std::size_t n_atoms_of(const std::string& ltl) {
    std::set<std::string> atoms;
    Formula(ltl).visit_post_order([&](Formula::Kind, const std::string* name) {
        if (name != nullptr && *name != "true" && *name != "false") {
            atoms.insert(*name);
        }
    });
    return atoms.size();
}

// Sets the policy for one scope and puts the default back after.
class ScopedTraceCounter {
   public:
    explicit ScopedTraceCounter(TraceCounter counter) {
        set_trace_counter(counter);
    }
    ScopedTraceCounter(const ScopedTraceCounter&) = delete;
    ScopedTraceCounter& operator=(const ScopedTraceCounter&) = delete;
    ScopedTraceCounter(ScopedTraceCounter&&) = delete;
    ScopedTraceCounter& operator=(ScopedTraceCounter&&) = delete;
    ~ScopedTraceCounter() { set_trace_counter(TraceCounter::Dfa); }
};

// Every operator the formula strings carry, constants, and formulae whose
// operands fold away at the trace's end.
const std::vector<std::string>& formulae() {
    static const std::vector<std::string> k_formulae = {
        "tc_p",
        "!tc_p",
        "tc_p & tc_q",
        "tc_p | tc_q",
        "tc_p -> tc_q",
        "tc_p <-> tc_q",
        "X tc_p",
        "X X tc_p",
        "!(X tc_p)",
        "F tc_p",
        "G tc_p",
        "tc_p U tc_q",
        "tc_p R tc_q",
        "tc_p W tc_q",
        "G (tc_p -> X tc_q)",
        "G (tc_p -> F tc_q)",
        "F G tc_p",
        "G F tc_p",
        "(tc_p U tc_q) R (X tc_r)",
        "(tc_p W false) & F tc_q",
        "X (tc_p W false)",
        "true",
        "false",
        "G true",
        "F false",
        "X false",
        "tc_p & !tc_p",
        "G ((tc_p & X tc_q) -> X X tc_r)",
    };
    return k_formulae;
}

TEST(test_unrolled_count_matches_brute_force_and_dfa) {
    for (const std::string& ltl : formulae()) {
        for (const std::size_t n_steps : {1U, 2U, 3U, 4U}) {
            for (const std::size_t n_free : {0U, 1U}) {
                const std::size_t n_total = n_atoms_of(ltl) + n_free;
                const Count expected = brute_force_count(ltl, n_free, n_steps);
                const Count unrolled =
                    count_traces_unrolled(ltl, n_total, n_steps);
                const Count dfa = count_traces_dfa(ltl, n_total, n_steps);
                const std::string label =
                    ltl + " at k = " + std::to_string(n_steps) + " over " +
                    std::to_string(n_total) + " atoms";
                expect(unrolled == expected,
                       "trace-counter: unrolled count of " + label +
                           " should equal the enumeration");
                expect(dfa == expected, "trace-counter: DFA count of " + label +
                                            " should equal the enumeration");
            }
        }
    }
}

TEST(test_unrolled_count_of_the_empty_trace_is_zero) {
    expect(count_traces_unrolled("G tc_p", 1, 0) == 0,
           "trace-counter: LTLf has no empty trace");
    expect(count_traces_unrolled("true", 1, 0) == 0,
           "trace-counter: not even for true");
}

TEST(test_unroll_ltlf_folds_constants) {
    expect(unroll_ltlf(Formula("G true"), 3).m_constant == true,
           "trace-counter: G true should fold to true");
    expect(unroll_ltlf(Formula("tc_p & !tc_p"), 3).m_constant == false,
           "trace-counter: p & !p should fold to false");
    expect(unroll_ltlf(Formula("X X tc_p"), 2).m_constant == true,
           "trace-counter: X X p should fold to true at k = 2");
    const UnrolledCnf cnf = unroll_ltlf(Formula("X tc_p"), 2);
    expect(!cnf.m_constant && cnf.m_shown.size() == 1 &&
               cnf.m_n_unused_atom_variables == 1,
           "trace-counter: X p at k = 2 should show p at position 1 only");
}

TEST(test_formula_shape_reads_the_features) {
    const FormulaShape shape =
        formula_shape(Formula("G ((tc_r & X tc_s) -> X X X (tc_g & true))"));
    expect(shape.m_next_depth == 3, "trace-counter: X depth should be 3");
    expect(shape.m_temporal_depth == 4,
           "trace-counter: temporal depth should be 4, G over X X X");
    expect(shape.m_n_atoms == 3,
           "trace-counter: three atoms, the constant aside");
    expect(choose_trace_counter(shape) == TraceCounter::Dfa,
           "trace-counter: a shallow formula should go to the DFA");
    FormulaShape deep = shape;
    deep.m_next_depth = k_shape_unrolled_min_next_depth;
    expect(choose_trace_counter(deep) == TraceCounter::Unrolled,
           "trace-counter: a deep chain of X should be unrolled");
}

TEST(test_every_policy_gives_the_same_counts) {
    // Atom names of their own: the memos below the policy key on them.
    const std::vector<std::string> cases = {
        "G ((tcp_r & X tcp_s) -> X X X X X X X X (tcp_g))",
        "G (tcp_r -> F tcp_g)",
        "(tcp_r U tcp_g) & G X tcp_s",
    };
    for (const std::string& ltl : cases) {
        const std::size_t n_total = n_atoms_of(ltl) + 1;
        for (const std::size_t n_steps : {1U, 5U, 10U}) {
            const Count dfa = count_traces_dfa(ltl, n_total, n_steps);
            for (const TraceCounter policy :
                 {TraceCounter::Dfa, TraceCounter::Unrolled, TraceCounter::Race,
                  TraceCounter::Shape}) {
                const ScopedTraceCounter scope(policy);
                expect(count_traces_by_policy(ltl, n_total, n_steps) == dfa,
                       "trace-counter: every policy should count " + ltl +
                           " at k = " + std::to_string(n_steps) +
                           " as the DFA");
            }
        }
    }
}

TEST(test_shape_policy_routes_by_next_depth) {
    const auto answers = [] {
        const std::scoped_lock lock(TraceCounterStats::mutex);
        return std::make_pair(TraceCounterStats::n_dfa_answers,
                              TraceCounterStats::n_unrolled_answers);
    };
    const ScopedTraceCounter scope(TraceCounter::Shape);
    const auto before = answers();
    (void)count_traces_by_policy("G (tcs_r -> X X X X X X X X X X X X tcs_g)",
                                 2, 9);
    const auto after_deep = answers();
    expect(after_deep.second == before.second + 1 &&
               after_deep.first == before.first,
           "trace-counter: shape should unroll a deep chain of X");
    (void)count_traces_by_policy("G (tcs_r -> X tcs_g)", 2, 9);
    const auto after_shallow = answers();
    expect(after_shallow.first == after_deep.first + 1,
           "trace-counter: shape should send a shallow formula to the DFA");
}

// Text that Formula::try_parse reads differently from Spot goes to the DFA,
// so every policy still counts what ltlf2dfa counts.
// Formula's grammar nests a chain of U, W or R to the left and puts `->`
// above `<->`, where Spot nests to the right and puts them on one level. The
// DFA path renders the parse before ltlf2dfa reads it, so both engines count
// what Formula reads.
TEST(test_engines_agree_where_the_grammar_differs_from_spot) {
    for (const std::string& ltl :
         {std::string("tcu_p U tcu_q U tcu_r"),
          std::string("tcu_p W tcu_q R tcu_r"),
          std::string("tcu_p -> tcu_q <-> tcu_r"),
          std::string("G (tcu_p -> (tcu_q U tcu_r U tcu_p))")}) {
        for (const std::size_t n_steps : {1U, 2U, 3U, 4U}) {
            const Count expected = brute_force_count(ltl, 0, n_steps);
            expect(count_traces_dfa(ltl, 3, n_steps) == expected,
                   "trace-counter: the DFA should count " + ltl +
                       " as Formula reads it");
            expect(count_traces_unrolled(ltl, 3, n_steps) == expected,
                   "trace-counter: the unrolling should count " + ltl +
                       " as Formula reads it");
        }
    }
}

// A ganak exec over budget is abandoned like an ltlf2dfa one, and the second
// ask is answered from the memo. The memo keys on the formula's shape with
// its atoms renamed, so this shape must be one no other test counts at k = 20.
TEST(test_unrolled_timeout_is_abandoned_and_memoised) {
    const std::string ltl =
        "G ((tct_a & X tct_b) -> X X X X X (tct_c | tct_d | !tct_a))";
    const std::chrono::milliseconds previous_timeout = ltl2tgba_timeout();
    std::size_t hits_before = 0;
    {
        const std::scoped_lock lock(TraceCounterStats::mutex);
        hits_before = TraceCounterStats::n_ganak_memo_hits;
    }
    set_ltl2tgba_timeout(std::chrono::milliseconds(1));
    expect_throws<Ltl2tgbaAbandoned>(
        [&] { (void)count_traces_unrolled(ltl, 4, 20); },
        "trace-counter: a 1 ms budget should abandon the ganak exec");
    expect_throws<Ltl2tgbaAbandoned>(
        [&] { (void)count_traces_unrolled(ltl, 4, 20); },
        "trace-counter: the abandonment should be memoised");
    set_ltl2tgba_timeout(previous_timeout);
    const std::scoped_lock lock(TraceCounterStats::mutex);
    expect(TraceCounterStats::n_ganak_memo_hits == hits_before + 1,
           "trace-counter: the second ask should not exec");
}

}  // namespace
