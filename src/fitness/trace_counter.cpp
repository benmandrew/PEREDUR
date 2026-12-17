#include "fitness/trace_counter.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "fitness/model_counter.hpp"
#include "formula_key.hpp"
#include "profile.hpp"
#include "prop_formula.hpp"
#include "runner/ganak.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"
#include "solver_calls.hpp"

namespace {

std::atomic<TraceCounter> g_trace_counter{TraceCounter::Dfa};

// The operators of a formula as the unrolling reads it: the Formula kinds,
// with the atoms `true` and `false` split out as constants.
enum class Op : std::uint8_t {
    True,
    False,
    Atom,
    Not,
    And,
    Or,
    Implies,
    Iff,
    Next,
    Eventually,
    Globally,
    Until,
    Release,
    WeakUntil,
};

bool is_temporal(Op oper) {
    return oper == Op::Next || oper == Op::Eventually || oper == Op::Globally ||
           oper == Op::Until || oper == Op::Release || oper == Op::WeakUntil;
}

// One node of a formula with structurally equal subtrees merged. Children
// precede their parents in the table.
struct DagNode {
    Op m_op = Op::True;
    int m_left = -1;   // the operand of a unary node
    int m_right = -1;  // the right operand of a binary node
    int m_atom = -1;   // the atom's index, for Op::Atom
};

struct Dag {
    std::vector<DagNode> m_nodes;
    std::size_t m_n_atoms = 0;
    int m_root = -1;
};

Op op_of(Formula::Kind kind) {
    switch (kind) {
        case Formula::Kind::Atom:
            return Op::Atom;
        case Formula::Kind::Not:
            return Op::Not;
        case Formula::Kind::And:
            return Op::And;
        case Formula::Kind::Or:
            return Op::Or;
        case Formula::Kind::Implies:
            return Op::Implies;
        case Formula::Kind::Iff:
            return Op::Iff;
        case Formula::Kind::Next:
            return Op::Next;
        case Formula::Kind::Eventually:
            return Op::Eventually;
        case Formula::Kind::Globally:
            return Op::Globally;
        case Formula::Kind::Until:
            return Op::Until;
        case Formula::Kind::Release:
            return Op::Release;
        case Formula::Kind::WeakUntil:
            return Op::WeakUntil;
    }
    assert(false);
    return Op::True;
}

bool is_unary(Op oper) {
    return oper == Op::Not || oper == Op::Next || oper == Op::Eventually ||
           oper == Op::Globally;
}

// Builds the merged table by an explicit post-order walk, since a formula can
// nest deeper than a worker thread's stack would take as recursion.
Dag build_dag(const Formula& formula) {
    Dag dag;
    std::map<std::string, int> atom_index;
    std::map<std::tuple<Op, int, int, int>, int> interned;
    std::vector<int> id_of(formula.n_subformulae(), -1);
    const auto intern = [&](const DagNode& node) {
        const auto key =
            std::make_tuple(node.m_op, node.m_left, node.m_right, node.m_atom);
        const auto found = interned.find(key);
        if (found != interned.end()) {
            return found->second;
        }
        const int node_id = static_cast<int>(dag.m_nodes.size());
        dag.m_nodes.push_back(node);
        interned.emplace(key, node_id);
        return node_id;
    };
    std::vector<std::pair<Formula::Subtree, bool>> stack;
    stack.emplace_back(formula.root(), false);
    while (!stack.empty()) {
        auto [subtree, expanded] = stack.back();
        stack.pop_back();
        const Op oper = op_of(subtree.kind());
        if (!expanded && oper != Op::Atom) {
            stack.emplace_back(subtree, true);
            if (is_unary(oper)) {
                stack.emplace_back(subtree.child(), false);
            } else {
                stack.emplace_back(subtree.right(), false);
                stack.emplace_back(subtree.left(), false);
            }
            continue;
        }
        DagNode node;
        node.m_op = oper;
        if (oper == Op::Atom) {
            const std::string& name = *subtree.atom_name();
            if (name == "true") {
                node.m_op = Op::True;
            } else if (name == "false") {
                node.m_op = Op::False;
            } else {
                const auto inserted = atom_index.emplace(
                    name, static_cast<int>(atom_index.size()));
                node.m_atom = inserted.first->second;
            }
        } else if (is_unary(oper)) {
            node.m_left = id_of[subtree.child().index()];
        } else {
            node.m_left = id_of[subtree.left().index()];
            node.m_right = id_of[subtree.right().index()];
        }
        assert(node.m_op == Op::True || node.m_op == Op::False ||
               node.m_op == Op::Atom || node.m_left >= 0);
        id_of[subtree.index()] = intern(node);
    }
    dag.m_n_atoms = atom_index.size();
    dag.m_root = id_of[formula.root().index()];
    return dag;
}

// Tseitin gates over literals, variable 1 being the constant true, with
// constants folded and each gate made once.
class CnfBuilder {
   public:
    static constexpr int k_true = 1;
    static constexpr int k_false = -1;

    explicit CnfBuilder(std::size_t n_reserved)
        : m_n_variables(n_reserved), m_clauses{{k_true}} {}

    int conjunction(std::vector<int> args) {
        if (std::find(args.begin(), args.end(), k_false) != args.end()) {
            return k_false;
        }
        args.erase(std::remove(args.begin(), args.end(), k_true), args.end());
        std::sort(args.begin(), args.end());
        args.erase(std::unique(args.begin(), args.end()), args.end());
        if (args.empty()) {
            return k_true;
        }
        if (args.size() == 1) {
            return args.front();
        }
        for (const int arg : args) {
            if (std::binary_search(args.begin(), args.end(), -arg)) {
                return k_false;
            }
        }
        const auto found = m_gates.find(args);
        if (found != m_gates.end()) {
            return found->second;
        }
        const int gate = static_cast<int>(++m_n_variables);
        std::vector<int> definition{gate};
        for (const int arg : args) {
            m_clauses.push_back({-gate, arg});
            definition.push_back(-arg);
        }
        m_clauses.push_back(std::move(definition));
        m_gates.emplace(std::move(args), gate);
        return gate;
    }

    int disjunction(std::vector<int> args) {
        for (int& arg : args) {
            arg = -arg;
        }
        return -conjunction(std::move(args));
    }

    int equivalence(int lhs, int rhs) {
        return disjunction(
            {conjunction({lhs, rhs}), conjunction({-lhs, -rhs})});
    }

    [[nodiscard]] std::size_t n_variables() const { return m_n_variables; }
    std::vector<std::vector<int>>& clauses() { return m_clauses; }

   private:
    std::size_t m_n_variables = 0;
    std::vector<std::vector<int>> m_clauses;
    std::map<std::vector<int>, int> m_gates;
};

// The first position @p need marks, or its size where it marks none.
std::size_t first_needed(const std::vector<bool>& need) {
    return static_cast<std::size_t>(std::find(need.begin(), need.end(), true) -
                                    need.begin());
}

// Marks in @p child_need the positions a node asked at @p need reads its
// operands at. A temporal node asked at i reads them at every position from i
// on; X reads them one position on; a Boolean node reads them where it is.
void mark_operand_positions(Op oper, const std::vector<bool>& need,
                            std::vector<bool>& child_need) {
    const std::size_t n_steps = need.size();
    const std::size_t first = first_needed(need);
    if (oper == Op::Next) {
        for (std::size_t pos = first; pos + 1 < n_steps; ++pos) {
            child_need[pos + 1] = child_need[pos + 1] || need[pos];
        }
    } else if (is_temporal(oper)) {
        std::fill(child_need.begin() + static_cast<std::ptrdiff_t>(first),
                  child_need.end(), true);
    } else {
        for (std::size_t pos = first; pos < n_steps; ++pos) {
            child_need[pos] = child_need[pos] || need[pos];
        }
    }
}

// Which positions each node is asked at, from the root's position 0 down.
std::vector<std::vector<bool>> needed_positions(const Dag& dag,
                                                std::size_t step_count) {
    std::vector<std::vector<bool>> need(dag.m_nodes.size(),
                                        std::vector<bool>(step_count, false));
    need[static_cast<std::size_t>(dag.m_root)][0] = true;
    for (std::size_t node_id = dag.m_nodes.size(); node_id-- > 0;) {
        const DagNode& node = dag.m_nodes[node_id];
        if (first_needed(need[node_id]) == step_count) {
            continue;
        }
        for (const int child : {node.m_left, node.m_right}) {
            if (child >= 0) {
                mark_operand_positions(node.m_op, need[node_id],
                                       need[static_cast<std::size_t>(child)]);
            }
        }
    }
    return need;
}

Count times_pow2(Count count, std::size_t exponent) {
    const Count result = std::ldexp(count, static_cast<int>(exponent));
    assert(std::isfinite(result));
    return result;
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         start)
        .count();
}

// Runs @p count, adding its wall time to @p engine's total however it exits.
template <typename Counter>
Count timed(TraceCounter engine, const Counter& count) {
    const auto start = std::chrono::steady_clock::now();
    const auto charge = [&] {
        const double elapsed = seconds_since(start);
        const std::scoped_lock lock(TraceCounterStats::mutex);
        (engine == TraceCounter::Dfa ? TraceCounterStats::dfa_s
                                     : TraceCounterStats::unrolled_s) +=
            elapsed;
    };
    try {
        const Count result = count();
        charge();
        return result;
    } catch (...) {
        charge();
        throw;
    }
}

void record_answer(TraceCounter engine) {
    const std::scoped_lock lock(TraceCounterStats::mutex);
    (engine == TraceCounter::Dfa ? TraceCounterStats::n_dfa_answers
                                 : TraceCounterStats::n_unrolled_answers)++;
}

const char* failure_of(const GanakTimedCount& result) {
    if (result.m_timed_out) {
        return "timed out";
    }
    return result.m_killed ? "was killed" : "failed";
}

Count count_parsed_unrolled(const Formula& formula, const std::string& ltl,
                            std::size_t n_total_atoms, std::size_t step_count) {
    PEREDUR_PROFILE_SCOPE("count/unrolled");
    if (step_count == 0) {
        return 0;  // LTLf has no empty trace.
    }
    // The ganak exec's cost depends on the formula and k alone, and an
    // abandonment is a property of the two, so the memo leaves out the
    // universe, which only scales the answer.
    const std::string memo_key =
        formula_key::renamed(ltl) + "|" + std::to_string(step_count);
    static std::unordered_set<std::string> abandoned;
    static std::mutex abandoned_mutex;
    {
        const std::scoped_lock lock(abandoned_mutex);
        if (abandoned.count(memo_key) != 0) {
            const std::scoped_lock stats_lock(TraceCounterStats::mutex);
            TraceCounterStats::n_ganak_memo_hits++;
            SolverCallStats::record_cache_hit(SolverTool::GanakUnrolled);
            throw Ltl2tgbaAbandoned("unrolled count abandoned for formula: " +
                                    ltl);
        }
    }
    const UnrolledCnf cnf = unroll_ltlf(formula, step_count);
    if (cnf.m_n_atoms > n_total_atoms) {
        throw std::invalid_argument(
            "count_traces_unrolled: the universe is smaller than the "
            "formula's atoms: " +
            ltl);
    }
    const std::size_t free_bits = (n_total_atoms - cnf.m_n_atoms) * step_count;
    if (cnf.m_constant) {
        return *cnf.m_constant ? times_pow2(1, n_total_atoms * step_count) : 0;
    }
    const GanakTimedCount result = run_ganak_on_dimacs_text_timed(
        unrolled_dimacs(cnf), ltl2tgba_timeout());
    {
        const std::scoped_lock lock(TraceCounterStats::mutex);
        TraceCounterStats::n_ganak_calls++;
        TraceCounterStats::ganak_s += result.m_wall_s;
        TraceCounterStats::ganak_cpu_s += result.m_cpu_s;
        TraceCounterStats::n_ganak_timeouts += result.m_timed_out ? 1 : 0;
        TraceCounterStats::n_ganak_killed += result.m_killed ? 1 : 0;
        SolverCallStats::record_call(SolverTool::GanakUnrolled);
        SolverCallStats::record_cpu(SolverTool::GanakUnrolled, result.m_cpu_s);
    }
    if (!result.m_count) {
        {
            const std::scoped_lock lock(abandoned_mutex);
            abandoned.insert(memo_key);
        }
        throw Ltl2tgbaAbandoned(std::string("ganak ") + failure_of(result) +
                                " on the unrolled formula: " + ltl);
    }
    return times_pow2(*result.m_count,
                      cnf.m_n_unused_atom_variables + free_bits);
}

std::optional<Formula> parse_for_unrolling(const std::string& ltl) {
    const std::optional<Formula> parsed = Formula::try_parse(ltl);
    if (!parsed) {
        const std::scoped_lock lock(TraceCounterStats::mutex);
        TraceCounterStats::n_unparsed++;
    }
    return parsed;
}

// Runs one engine alone: Dfa, or Unrolled on a parsed formula.
Count count_single(TraceCounter engine, const std::optional<Formula>& parsed,
                   const std::string& ltl, std::size_t n_total_atoms,
                   std::size_t step_count) {
    if (engine == TraceCounter::Unrolled && parsed) {
        const Count count = timed(TraceCounter::Unrolled, [&] {
            return count_parsed_unrolled(*parsed, ltl, n_total_atoms,
                                         step_count);
        });
        record_answer(TraceCounter::Unrolled);
        return count;
    }
    const Count count = timed(TraceCounter::Dfa, [&] {
        return count_traces_dfa(ltl, n_total_atoms, step_count);
    });
    record_answer(TraceCounter::Dfa);
    return count;
}

// Which engine a race's answer came from.
constexpr int k_no_winner = 0;
constexpr int k_dfa_won = 1;
constexpr int k_unrolled_won = 2;

// Both engines at once, the DFA on this thread and the unrolling on another.
// The first to answer kills the other's exec in flight (see ExecCancelScope);
// a killed exec raises ExecCancelled past every runner, so it leaves nothing
// in their memos. One engine failing leaves the other to finish.
Count race(const Formula& formula, const std::string& ltl,
           std::size_t n_total_atoms, std::size_t step_count) {
    struct Shared {
        std::atomic<int> m_winner{k_no_winner};
        std::atomic<bool> m_kill_dfa{false};
        std::atomic<bool> m_kill_unrolled{false};
        std::optional<Count> m_unrolled;
        std::exception_ptr m_unrolled_error;
    };
    auto shared = std::make_shared<Shared>();
    const SolverMechanism mechanism = SolverCallScope::current();
    // The caller's run cancellation reaches the unrolling's thread too, so a
    // cancelled run never waits on it here.
    const std::atomic<bool>* const run_cancel = RunCancelScope::current();
    std::thread unrolled([&shared, &formula, &ltl, n_total_atoms, step_count,
                          mechanism, run_cancel] {
        const SolverCallScope tag(mechanism);
        const RunCancelScope inherit(run_cancel);
        try {
            const ExecCancelScope scope(shared->m_kill_unrolled);
            shared->m_unrolled = timed(TraceCounter::Unrolled, [&] {
                return count_parsed_unrolled(formula, ltl, n_total_atoms,
                                             step_count);
            });
            int expected = k_no_winner;
            if (shared->m_winner.compare_exchange_strong(expected,
                                                         k_unrolled_won)) {
                shared->m_kill_dfa.store(true);
            }
        } catch (const ExecCancelled&) {
            // The DFA answered first, and m_winner says so.
            shared->m_unrolled.reset();
        } catch (...) {
            shared->m_unrolled_error = std::current_exception();
        }
    });
    std::optional<Count> dfa;
    std::exception_ptr dfa_error;
    try {
        const ExecCancelScope scope(shared->m_kill_dfa);
        dfa = timed(TraceCounter::Dfa, [&] {
            return count_traces_dfa(ltl, n_total_atoms, step_count);
        });
        int expected = k_no_winner;
        if (shared->m_winner.compare_exchange_strong(expected, k_dfa_won)) {
            shared->m_kill_unrolled.store(true);
        }
    } catch (const ExecCancelled&) {
        // The unrolling answered first, and m_winner says so.
        dfa.reset();
    } catch (...) {
        dfa_error = std::current_exception();
    }
    unrolled.join();
    const int winner = shared->m_winner.load();
    if (winner == k_dfa_won && dfa) {
        record_answer(TraceCounter::Dfa);
        return *dfa;
    }
    if (winner == k_unrolled_won && shared->m_unrolled) {
        record_answer(TraceCounter::Unrolled);
        return *shared->m_unrolled;
    }
    // Neither answered: both failed, or a cancellation from outside the race
    // reached an exec. The DFA's error is the one today's runs raise.
    if (dfa_error) {
        std::rethrow_exception(dfa_error);
    }
    if (shared->m_unrolled_error) {
        std::rethrow_exception(shared->m_unrolled_error);
    }
    throw ExecCancelled{};
}

// The unrolling of one formula: the literal of each node at each position
// it is asked at, built bottom-up over the merged table.
class Unroller {
   public:
    Unroller(const Dag& dag, std::size_t n_steps)
        : m_dag(dag),
          m_n_steps(n_steps),
          m_n_atom_variables(dag.m_n_atoms * n_steps),
          m_cnf(1 + m_n_atom_variables),
          m_need(needed_positions(dag, n_steps)),
          m_literal(dag.m_nodes.size(), std::vector<int>(n_steps, 0)) {}

    UnrolledCnf run() {
        for (std::size_t node_id = 0; node_id < m_dag.m_nodes.size();
             ++node_id) {
            const std::size_t first = first_needed(m_need[node_id]);
            if (first == m_n_steps) {
                continue;
            }
            const DagNode& node = m_dag.m_nodes[node_id];
            if (is_temporal(node.m_op) && node.m_op != Op::Next) {
                unroll_temporal(node_id, first);
                continue;
            }
            for (std::size_t pos = first; pos < m_n_steps; ++pos) {
                if (m_need[node_id][pos]) {
                    m_literal[node_id][pos] = state_literal(node, pos);
                }
            }
        }
        return finish();
    }

   private:
    [[nodiscard]] int value(int node_id, std::size_t pos) const {
        const int literal = m_literal[static_cast<std::size_t>(node_id)][pos];
        assert(literal != 0);
        return literal;
    }

    // Atom `atom` at position `pos` is variable 2 + atom * k + pos; variable
    // 1 is true.
    [[nodiscard]] int atom_variable(int atom, std::size_t pos) const {
        return static_cast<int>(
            2 + (static_cast<std::size_t>(atom) * m_n_steps) + pos);
    }

    // A node that is not F, G, U, R or W, at one position.
    int state_literal(const DagNode& node, std::size_t pos) {
        switch (node.m_op) {
            case Op::True:
                return CnfBuilder::k_true;
            case Op::False:
                return CnfBuilder::k_false;
            case Op::Atom:
                return atom_variable(node.m_atom, pos);
            case Op::Not:
                return -value(node.m_left, pos);
            case Op::And:
                return m_cnf.conjunction(
                    {value(node.m_left, pos), value(node.m_right, pos)});
            case Op::Or:
                return m_cnf.disjunction(
                    {value(node.m_left, pos), value(node.m_right, pos)});
            case Op::Implies:
                return m_cnf.disjunction(
                    {-value(node.m_left, pos), value(node.m_right, pos)});
            case Op::Iff:
                return m_cnf.equivalence(value(node.m_left, pos),
                                         value(node.m_right, pos));
            case Op::Next:
                // Weak: past the last position it holds.
                return pos + 1 < m_n_steps ? value(node.m_left, pos + 1)
                                           : CnfBuilder::k_true;
            default:
                assert(false);
                return CnfBuilder::k_true;
        }
    }

    // F, G, U, R or W from position k backwards to @p first. At k, one past
    // the end, G, W and R hold and F and U do not; each position's value is
    // its operands' there and the value one position on.
    void unroll_temporal(std::size_t node_id, std::size_t first) {
        const DagNode& node = m_dag.m_nodes[node_id];
        const bool holds_at_end = node.m_op == Op::Globally ||
                                  node.m_op == Op::WeakUntil ||
                                  node.m_op == Op::Release;
        int next = holds_at_end ? CnfBuilder::k_true : CnfBuilder::k_false;
        for (std::size_t pos = m_n_steps; pos-- > first;) {
            const int lhs = value(node.m_left, pos);
            int current = 0;
            switch (node.m_op) {
                case Op::Globally:
                    current = m_cnf.conjunction({lhs, next});
                    break;
                case Op::Eventually:
                    current = m_cnf.disjunction({lhs, next});
                    break;
                case Op::Until:
                case Op::WeakUntil:
                    current =
                        m_cnf.disjunction({value(node.m_right, pos),
                                           m_cnf.conjunction({lhs, next})});
                    break;
                default:  // Release
                    current =
                        m_cnf.conjunction({value(node.m_right, pos),
                                           m_cnf.disjunction({lhs, next})});
                    break;
            }
            m_literal[node_id][pos] = current;
            next = current;
        }
    }

    UnrolledCnf finish() {
        UnrolledCnf out;
        out.m_n_atoms = m_dag.m_n_atoms;
        out.m_n_variables = m_cnf.n_variables();
        const int root = value(m_dag.m_root, 0);
        if (root == CnfBuilder::k_true || root == CnfBuilder::k_false) {
            out.m_constant = root == CnfBuilder::k_true;
            return out;
        }
        m_cnf.clauses().push_back({root});
        std::vector<bool> used(m_n_atom_variables, false);
        for (const std::vector<int>& clause : m_cnf.clauses()) {
            for (const int literal : clause) {
                const auto variable =
                    static_cast<std::size_t>(std::abs(literal));
                if (variable >= 2 && variable < 2 + m_n_atom_variables) {
                    used[variable - 2] = true;
                }
            }
        }
        for (std::size_t index = 0; index < m_n_atom_variables; ++index) {
            if (used[index]) {
                out.m_shown.push_back(static_cast<int>(index + 2));
            } else {
                ++out.m_n_unused_atom_variables;
            }
        }
        out.m_clauses = std::move(m_cnf.clauses());
        return out;
    }

    const Dag& m_dag;
    std::size_t m_n_steps;
    std::size_t m_n_atom_variables;
    CnfBuilder m_cnf;
    std::vector<std::vector<bool>> m_need;
    std::vector<std::vector<int>> m_literal;
};

}  // namespace

UnrolledCnf unroll_ltlf(const Formula& formula, std::size_t step_count) {
    assert(step_count >= 1);
    const Dag dag = build_dag(formula);
    return Unroller(dag, step_count).run();
}

std::string unrolled_dimacs(const UnrolledCnf& cnf) {
    std::string text = "c t pmc\np cnf " + std::to_string(cnf.m_n_variables) +
                       " " + std::to_string(cnf.m_clauses.size()) +
                       "\nc p show";
    for (const int variable : cnf.m_shown) {
        text += " " + std::to_string(variable);
    }
    text += " 0\n";
    for (const std::vector<int>& clause : cnf.m_clauses) {
        for (const int literal : clause) {
            text += std::to_string(literal);
            text += ' ';
        }
        text += "0\n";
    }
    return text;
}

Count count_traces_unrolled(const std::string& ltl, std::size_t n_total_atoms,
                            std::size_t step_count) {
    const std::optional<Formula> parsed = Formula::try_parse(ltl);
    if (!parsed) {
        throw std::invalid_argument("count_traces_unrolled: cannot parse " +
                                    ltl);
    }
    return count_parsed_unrolled(*parsed, ltl, n_total_atoms, step_count);
}

Count count_traces_dfa(const std::string& ltl, std::size_t n_total_atoms,
                       std::size_t step_count) {
    const TransferSystem system =
        build_transfer_system_from_ltl(ltl, n_total_atoms);
    return count_traces(system, step_count);
}

FormulaShape formula_shape(const Formula& formula) {
    FormulaShape shape;
    shape.m_size = formula.n_subformulae();
    std::set<std::string> atoms;
    struct Visit {
        Formula::Subtree m_subtree;
        std::size_t m_next_depth = 0;
        std::size_t m_temporal_depth = 0;
    };
    std::vector<Visit> stack{{formula.root(), 0, 0}};
    while (!stack.empty()) {
        const Visit visit = stack.back();
        stack.pop_back();
        const Op oper = op_of(visit.m_subtree.kind());
        const std::size_t next_depth =
            visit.m_next_depth + (oper == Op::Next ? 1 : 0);
        const std::size_t temporal_depth =
            visit.m_temporal_depth + (is_temporal(oper) ? 1 : 0);
        shape.m_next_depth = std::max(shape.m_next_depth, next_depth);
        shape.m_temporal_depth =
            std::max(shape.m_temporal_depth, temporal_depth);
        if (oper == Op::Atom) {
            const std::string& name = *visit.m_subtree.atom_name();
            if (name != "true" && name != "false") {
                atoms.insert(name);
            }
        } else if (is_unary(oper)) {
            stack.push_back(
                {visit.m_subtree.child(), next_depth, temporal_depth});
        } else {
            stack.push_back(
                {visit.m_subtree.left(), next_depth, temporal_depth});
            stack.push_back(
                {visit.m_subtree.right(), next_depth, temporal_depth});
        }
    }
    shape.m_n_atoms = atoms.size();
    return shape;
}

TraceCounter choose_trace_counter(const FormulaShape& shape) {
    return shape.m_next_depth >= k_shape_unrolled_min_next_depth
               ? TraceCounter::Unrolled
               : TraceCounter::Dfa;
}

void set_trace_counter(TraceCounter counter) { g_trace_counter.store(counter); }

TraceCounter trace_counter() { return g_trace_counter.load(); }

Count count_traces_by_policy(const std::string& ltl, std::size_t n_total_atoms,
                             std::size_t step_count) {
    const TraceCounter policy = trace_counter();
    try {
        if (policy == TraceCounter::Dfa) {
            return count_single(TraceCounter::Dfa, std::nullopt, ltl,
                                n_total_atoms, step_count);
        }
        const std::optional<Formula> parsed = parse_for_unrolling(ltl);
        if (policy == TraceCounter::Race && parsed) {
            return race(*parsed, ltl, n_total_atoms, step_count);
        }
        const TraceCounter engine =
            policy == TraceCounter::Shape && parsed
                ? choose_trace_counter(formula_shape(*parsed))
                : policy;
        return count_single(engine, parsed, ltl, n_total_atoms, step_count);
    } catch (const Ltl2tgbaAbandoned&) {
        const std::scoped_lock lock(TraceCounterStats::mutex);
        TraceCounterStats::n_abandoned++;
        throw;
    }
}
