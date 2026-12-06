// libFuzzer differential target for the bounded model counting behind
// semantic similarity, the scoring core of the GA.
//
// Two quantities are counted, by several counters each:
//
// - The models of a propositional guard over the atoms it mentions.
//   count_guard_models (src/fitness/transfer_matrix.cpp) answers `t` and `f`
//   itself, sends a guard of up to k_exhaustive_count_max_atoms atoms to
//   count_models_exhaustively, a wider disjunction of cubes to count_dnf_label
//   (whose fallback counts the negation's CNF through ganak), and anything
//   else to run_ganak_on_formula. Guard cases check each of these against a
//   truth table enumerated here, whatever path the dispatcher would choose.
//   count_dnf_label is also run with a small work limit, so its CNF fallback
//   is taken, both with a DIMACS counter enumerated here and with ganak.
// - The length-k traces of an LTL formula over n atoms, count_traces over the
//   automaton build_transfer_system_from_ltl makes with ltlf2dfa. Its value is
//   the number of traces of exactly k letters on which the formula holds read
//   over finite traces (LTLf, with a weak X that holds at the last letter),
//   and 0 for k = 0 (include/fitness/model_counter.hpp). The target counts
//   the same thing by enumerating every word of k letters and evaluating the
//   formula on it under those semantics, wherever n k is at most
//   k_max_word_bits. A formula built from propositional operators and X also
//   has a ground truth at larger k: past its X depth d it reads no more
//   letters, so for k > d the count is the number of words of d + 1 letters
//   that satisfy it, times 2^(n (k - d - 1)).
//
// Every full LTL case also checks what "Cache keys" in
// docs/dev/performance.md relies on: a count is invariant under a bijection on
// the atoms (cached_count_traces keys on formula_key::renamed), and a free atom
// doubles every transition weight, so one more atom in the universe multiplies
// the count by exactly 2^k. And autfilt confirms that ltlf2dfa's automaton is
// deterministic, without which a count of runs is no count of traces.
//
// FRETISH requirement pairs check the documented properties of the score
// (include/fitness/semantic_similarity.hpp): the conjunction's count is at
// most either individual count at every bound, the score is in [0, 1], past
// every timing's horizon it is what semantic_similarity_from_counts makes of
// the three counts, and a requirement against itself scores 1.
//
// Count is a long double with a 64-bit mantissa. Every count here is an
// integer below 2^60 (at most 8 guard atoms, or n atoms times k steps kept
// under 60), and sums and products of such integers that stay below 2^64 are
// exact, so counts are compared with ==: any difference is a wrong count, not
// rounding.
//
// Ganak is a subprocess forked from this ASan process, so it runs only on the
// guard cases one input byte selects, about one in sixteen. ltlf2dfa and
// autfilt go through the Spot fork server.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fitness/dnf_count.hpp"
#include "fitness/exhaustive_count.hpp"
#include "fitness/model_counter.hpp"
#include "fitness/semantic_similarity.hpp"
#include "fitness/transfer_matrix.hpp"
#include "formula_key.hpp"
#include "fuzz_check.hpp"
#include "fuzz_support.hpp"
#include "requirement.hpp"
#include "runner/formula_input.hpp"
#include "runner/ganak.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"

namespace {

using fuzz::ByteConsumer;
using fuzz::generate_formula;

// Guard atoms: eight, so a guard can be wider than the four trace atoms. None
// is a FRET keyword or starts with an LTL operator letter.
constexpr std::array<const char*, 8> k_guard_atoms = {"p", "q", "r", "w",
                                                      "s", "v", "y", "z"};

// The trace ground truth enumerates 2^(n_atoms * letters) words; this caps the
// exponent.
constexpr std::size_t k_max_word_bits = 16;
constexpr std::size_t k_max_x_depth = 3;
// Four, so 2^(n_atoms * bound) stays well inside a Count's exact range.
constexpr std::size_t k_trace_atoms = 4;
static_assert(k_trace_atoms < fuzz::k_atoms.size());

// Fails the check @p key (fuzz_check.hpp) with @p what and @p context.
[[noreturn]] void report(std::string_view key, const std::string& what,
                         const std::string& context) {
    fuzz::fail(key, "counting_fuzzer: " + what + "\n" + context);
}

std::string show(Count count) {
    std::ostringstream out;
    out.precision(21);
    out << count;
    return out.str();
}

void expect_count(const char* counter, Count got, Count want,
                  const std::string& context) {
    if (got != want) {
        report(fuzz::key_from(std::string(counter) + " count"),
               std::string(counter) + " counted " + show(got) + ", expected " +
                   show(want),
               context);
    }
}

// ------------------------------------------------------------ formula AST --

enum class Op : std::uint8_t {
    Atom,
    True,
    False,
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

struct Node {
    Op m_op = Op::Atom;
    std::size_t m_atom = 0;
    std::unique_ptr<Node> m_lhs;
    std::unique_ptr<Node> m_rhs;
};

enum class Fragment : std::uint8_t { Propositional, NextOnly, Full };

struct GenerateOptions {
    Fragment m_fragment = Fragment::Propositional;
    std::size_t m_n_atoms = 1;
    bool m_constants = false;
};

std::unique_ptr<Node> leaf(ByteConsumer& bytes, const GenerateOptions& opts) {
    auto node = std::make_unique<Node>();
    const std::uint32_t extra = opts.m_constants ? 2 : 0;
    const std::uint32_t choice =
        bytes.next(static_cast<std::uint32_t>(opts.m_n_atoms) + extra);
    if (choice == opts.m_n_atoms) {
        node->m_op = Op::True;
    } else if (choice == opts.m_n_atoms + 1) {
        node->m_op = Op::False;
    } else {
        node->m_atom = choice;
    }
    return node;
}

// A formula nested at most `depth` levels, with at most `x_budget` nested X
// operators on any path.
std::unique_ptr<Node> generate(ByteConsumer& bytes, int depth,
                               std::size_t x_budget,
                               const GenerateOptions& opts) {
    if (depth <= 0 || bytes.next(4) == 0) {
        return leaf(bytes, opts);
    }
    static constexpr std::array<Op, 5> k_prop = {Op::Not, Op::And, Op::Or,
                                                 Op::Implies, Op::Iff};
    static constexpr std::array<Op, 11> k_full = {
        Op::Not,   Op::And,     Op::Or,         Op::Implies,
        Op::Iff,   Op::Next,    Op::Eventually, Op::Globally,
        Op::Until, Op::Release, Op::WeakUntil};
    Op op = Op::Not;
    switch (opts.m_fragment) {
        case Fragment::Propositional:
            op = k_prop[bytes.next(k_prop.size())];
            break;
        case Fragment::NextOnly: {
            const std::uint32_t pick = bytes.next(k_prop.size() + 2);
            op = pick < k_prop.size() ? k_prop[pick] : Op::Next;
            if (op == Op::Next && x_budget == 0) {
                op = Op::Not;
            }
            break;
        }
        case Fragment::Full:
            op = k_full[bytes.next(k_full.size())];
            break;
    }
    auto node = std::make_unique<Node>();
    node->m_op = op;
    const std::size_t child_budget =
        op == Op::Next && x_budget > 0 ? x_budget - 1 : x_budget;
    node->m_lhs = generate(bytes, depth - 1, child_budget, opts);
    const bool binary = op != Op::Not && op != Op::Next &&
                        op != Op::Eventually && op != Op::Globally;
    if (binary) {
        node->m_rhs = generate(bytes, depth - 1, child_budget, opts);
    }
    return node;
}

// `names[i]` spells atom i, so a permutation of the names is a renaming.
std::string render(const Node& node, const std::vector<std::string>& names) {
    const auto unary = [&](const char* op) {
        return std::string(op) + "(" + render(*node.m_lhs, names) + ")";
    };
    const auto binary = [&](const char* op) {
        return "(" + render(*node.m_lhs, names) + ") " + op + " (" +
               render(*node.m_rhs, names) + ")";
    };
    switch (node.m_op) {
        case Op::Atom:
            return names[node.m_atom];
        case Op::True:
            return "true";
        case Op::False:
            return "false";
        case Op::Not:
            return unary("!");
        case Op::And:
            return binary("&");
        case Op::Or:
            return binary("|");
        case Op::Implies:
            return binary("->");
        case Op::Iff:
            return binary("<->");
        case Op::Next:
            return unary("X");
        case Op::Eventually:
            return unary("F");
        case Op::Globally:
            return unary("G");
        case Op::Until:
            return binary("U");
        case Op::Release:
            return binary("R");
        case Op::WeakUntil:
            return binary("W");
    }
    return "";
}

void collect_atoms(const Node& node, std::set<std::size_t>& atoms) {
    if (node.m_op == Op::Atom) {
        atoms.insert(node.m_atom);
    }
    if (node.m_lhs) {
        collect_atoms(*node.m_lhs, atoms);
    }
    if (node.m_rhs) {
        collect_atoms(*node.m_rhs, atoms);
    }
}

std::size_t x_depth(const Node& node) {
    std::size_t below = 0;
    if (node.m_lhs) {
        below = x_depth(*node.m_lhs);
    }
    if (node.m_rhs) {
        below = std::max(below, x_depth(*node.m_rhs));
    }
    return below + (node.m_op == Op::Next ? 1 : 0);
}

// Evaluates a formula at position `pos` of the finite trace `word` under
// LTLf semantics with a weak X, letter i's bit j being atom j's value at step
// i. `pos` is below the word's length.
bool evaluate(const Node& node, const std::vector<std::uint32_t>& word,
              std::size_t pos) {
    const std::size_t end = word.size();
    switch (node.m_op) {
        case Op::Atom:
            return ((word[pos] >> node.m_atom) & 1U) != 0;
        case Op::True:
            return true;
        case Op::False:
            return false;
        case Op::Not:
            return !evaluate(*node.m_lhs, word, pos);
        case Op::And:
            return evaluate(*node.m_lhs, word, pos) &&
                   evaluate(*node.m_rhs, word, pos);
        case Op::Or:
            return evaluate(*node.m_lhs, word, pos) ||
                   evaluate(*node.m_rhs, word, pos);
        case Op::Implies:
            return !evaluate(*node.m_lhs, word, pos) ||
                   evaluate(*node.m_rhs, word, pos);
        case Op::Iff:
            return evaluate(*node.m_lhs, word, pos) ==
                   evaluate(*node.m_rhs, word, pos);
        case Op::Next:
            return pos + 1 == end || evaluate(*node.m_lhs, word, pos + 1);
        case Op::Eventually:
            for (std::size_t i = pos; i < end; ++i) {
                if (evaluate(*node.m_lhs, word, i)) {
                    return true;
                }
            }
            return false;
        case Op::Globally:
            for (std::size_t i = pos; i < end; ++i) {
                if (!evaluate(*node.m_lhs, word, i)) {
                    return false;
                }
            }
            return true;
        case Op::Until:
        case Op::WeakUntil:
            for (std::size_t i = pos; i < end; ++i) {
                if (evaluate(*node.m_rhs, word, i)) {
                    return true;
                }
                if (!evaluate(*node.m_lhs, word, i)) {
                    return false;
                }
            }
            return node.m_op == Op::WeakUntil;
        case Op::Release:
            // The dual of U: the right side holds up to and including the
            // first step where the left does, or to the end.
            for (std::size_t i = pos; i < end; ++i) {
                if (!evaluate(*node.m_rhs, word, i)) {
                    return false;
                }
                if (evaluate(*node.m_lhs, word, i)) {
                    return true;
                }
            }
            return true;
    }
    std::abort();
}

std::vector<std::string> atom_names(const char* const* atoms, std::size_t n,
                                    ByteConsumer* shuffle) {
    std::vector<std::string> names(atoms, atoms + n);
    if (shuffle != nullptr) {
        for (std::size_t i = n; i > 1; --i) {
            const std::size_t j = shuffle->next(static_cast<std::uint32_t>(i));
            std::swap(names[i - 1], names[j]);
        }
    }
    return names;
}

Count pow2(std::size_t exponent) {
    return std::ldexp(Count{1}, static_cast<int>(exponent));
}

// The traces of `letters` letters over `n_atoms` atoms that satisfy `root`,
// by enumeration. LTLf has no empty trace, so none at 0 letters.
Count enumerate_traces(const Node& root, std::size_t n_atoms,
                       std::size_t letters) {
    if (letters == 0) {
        return 0;
    }
    Count satisfying = 0;
    std::vector<std::uint32_t> word(letters, 0);
    const std::uint32_t letter_mask = (1U << n_atoms) - 1;
    for (std::uint64_t bits = 0; bits < (1ULL << (n_atoms * letters)); ++bits) {
        for (std::size_t i = 0; i < letters; ++i) {
            word[i] =
                static_cast<std::uint32_t>(bits >> (i * n_atoms)) & letter_mask;
        }
        satisfying += evaluate(root, word, 0) ? 1 : 0;
    }
    return satisfying;
}

// ------------------------------------------------------------ guard cases --

// Counts a DIMACS CNF's models over its declared variables by enumeration.
// Stands in for ganak as count_dnf_label's fallback.
Count brute_cnf(const std::string& dimacs) {
    std::istringstream in(dimacs);
    std::string token;
    std::size_t n_vars = 0;
    std::vector<std::vector<int>> clauses;
    std::vector<int> clause;
    while (in >> token) {
        if (token == "c") {
            std::getline(in, token);
            continue;
        }
        if (token == "p") {
            std::string format;
            std::size_t n_clauses = 0;
            in >> format >> n_vars >> n_clauses;
            continue;
        }
        const int literal = std::stoi(token);
        if (literal == 0) {
            clauses.push_back(clause);
            clause.clear();
        } else {
            clause.push_back(literal);
        }
    }
    if (n_vars > 20) {
        report("brute-cnf-size", "brute_cnf: too many variables", dimacs);
    }
    std::uint64_t models = 0;
    for (std::uint64_t assignment = 0; assignment < (1ULL << n_vars);
         ++assignment) {
        const bool all = std::all_of(
            clauses.begin(), clauses.end(), [&](const std::vector<int>& cl) {
                return std::any_of(cl.begin(), cl.end(), [&](int lit) {
                    const auto var = static_cast<std::size_t>(std::abs(lit));
                    const bool value = ((assignment >> (var - 1)) & 1U) != 0;
                    return lit > 0 ? value : !value;
                });
            });
        models += all ? 1 : 0;
    }
    return static_cast<Count>(models);
}

void propositional_guard_case(ByteConsumer& bytes, bool use_ganak) {
    GenerateOptions opts;
    opts.m_n_atoms = bytes.next(k_guard_atoms.size()) + 1;
    const std::unique_ptr<Node> root = generate(bytes, 5, 0, opts);
    const std::vector<std::string> names =
        atom_names(k_guard_atoms.data(), opts.m_n_atoms, nullptr);
    const std::string guard = render(*root, names);

    // Truth over the atoms mentioned, renumbered densely.
    std::set<std::size_t> mentioned;
    collect_atoms(*root, mentioned);
    std::vector<std::size_t> to_dense(opts.m_n_atoms, 0);
    std::size_t next = 0;
    for (const std::size_t atom : mentioned) {
        to_dense[atom] = next++;
    }
    Count truth = 0;
    for (std::uint32_t dense = 0; dense < (1U << mentioned.size()); ++dense) {
        std::uint32_t letter = 0;
        for (const std::size_t atom : mentioned) {
            letter |= ((dense >> to_dense[atom]) & 1U) << atom;
        }
        truth += evaluate(*root, {letter}, 0) ? 1 : 0;
    }

    const std::string context = "  guard: " + guard + "\n";
    const std::optional<Count> exhaustive = count_models_exhaustively(guard);
    if (!exhaustive) {
        report("exhaustive-declined-guard",
               "count_models_exhaustively declined a propositional guard",
               context);
    }
    expect_count("count_models_exhaustively", *exhaustive, truth, context);
    if (use_ganak) {
        expect_count("run_ganak_on_formula", run_ganak_on_formula(guard), truth,
                     context);
    }
}

void dnf_guard_case(ByteConsumer& bytes, bool use_ganak) {
    const std::size_t n_aps = bytes.next(k_guard_atoms.size()) + 1;
    const std::size_t n_cubes = bytes.next(6) + 1;
    std::vector<std::vector<int>> cubes;  // +(i + 1) or -(i + 1)
    std::string label;
    std::string named;
    std::set<std::size_t> mentioned;
    for (std::size_t c = 0; c < n_cubes; ++c) {
        const std::size_t n_literals = bytes.next(4) + 1;
        std::vector<int> cube;
        std::string cube_label;
        std::string cube_named;
        for (std::size_t l = 0; l < n_literals; ++l) {
            const std::size_t ap =
                bytes.next(static_cast<std::uint32_t>(n_aps));
            const bool negated = bytes.next(2) == 0;
            mentioned.insert(ap);
            cube.push_back((negated ? -1 : 1) * static_cast<int>(ap + 1));
            const std::string sep =
                l == 0 ? "" : (bytes.next(2) != 0 ? " & " : "&");
            cube_label += sep + (negated ? "!" : "") + std::to_string(ap);
            cube_named += (l == 0 ? "" : " & ") +
                          std::string(negated ? "!" : "") + "(" +
                          k_guard_atoms[ap] + ")";
        }
        cubes.push_back(cube);
        label += (c == 0 ? "" : " | ") + cube_label;
        named += (c == 0 ? "" : " | ") + cube_named;
    }

    Count truth = 0;
    std::vector<std::size_t> dense(mentioned.begin(), mentioned.end());
    for (std::uint32_t bits = 0; bits < (1U << dense.size()); ++bits) {
        std::vector<bool> value(n_aps, false);
        for (std::size_t i = 0; i < dense.size(); ++i) {
            value[dense[i]] = ((bits >> i) & 1U) != 0;
        }
        const bool any = std::any_of(
            cubes.begin(), cubes.end(), [&](const std::vector<int>& cube) {
                return std::all_of(cube.begin(), cube.end(), [&](int lit) {
                    const bool v =
                        value[static_cast<std::size_t>(std::abs(lit) - 1)];
                    return lit > 0 ? v : !v;
                });
            });
        truth += any ? 1 : 0;
    }

    const std::string context =
        "  label: " + label + "\n  named: " + named + "\n";
    // As count_guard_models spells it for count_models_exhaustively.
    const std::optional<Count> exhaustive = count_models_exhaustively(named);
    if (!exhaustive) {
        report("exhaustive-declined-cubes",
               "count_models_exhaustively declined a cube disjunction",
               context);
    }
    expect_count("count_models_exhaustively", *exhaustive, truth, context);

    const std::optional<Count> split = count_dnf_label(label, brute_cnf);
    if (!split) {
        report("dnf-declined-cubes",
               "count_dnf_label declined a cube disjunction", context);
    }
    expect_count("count_dnf_label (split)", *split, truth, context);

    // A work limit this small hands most labels to the CNF of the negation.
    const std::size_t limit = bytes.next(4);
    const std::optional<Count> fallback =
        count_dnf_label(label, brute_cnf, limit);
    expect_count("count_dnf_label (CNF fallback, enumerated)",
                 fallback.value_or(-1), truth,
                 context + "  work limit: " + std::to_string(limit) + "\n");
    if (use_ganak) {
        const std::optional<Count> via_ganak = count_dnf_label(
            label,
            [](const std::string& dimacs) {
                return run_ganak_on_dimacs_text(dimacs);
            },
            0);
        expect_count("count_dnf_label (CNF fallback, ganak)",
                     via_ganak.value_or(-1), truth, context);
    }
}

// ------------------------------------------------------------ trace cases --

Count count_ltl(const std::string& ltl, std::size_t n_atoms, std::size_t k) {
    return count_traces(build_transfer_system_from_ltl(ltl, n_atoms), k);
}

// count_traces counts runs, which are traces only on a deterministic
// automaton, and ltlf2dfa documents that it builds one.
void expect_deterministic(const std::string& ltl, const std::string& context) {
    const ProcessResult result = execute_and_capture_with_input(
        {autfilt_path(), "--is-deterministic", "--count"},
        run_ltlf2dfa_for_counting(ltl));
    if (result.m_exit_code > 1) {
        report("autfilt-exit",
               "autfilt exited " + std::to_string(result.m_exit_code),
               context + result.m_output);
    }
    if (result.m_output.rfind('1', 0) != 0) {
        report("nondeterministic-automaton",
               "ltlf2dfa built a nondeterministic automaton for " + ltl,
               context);
    }
}

// count_traces documents its value as the accepted traces of length k, of
// which there are at most 2^(n k).
void expect_within_trace_total(const char* counter, Count count, std::size_t n,
                               std::size_t k, const std::string& context) {
    if (count > pow2(n * k)) {
        report(fuzz::key_from(std::string(counter) + " trace total"),
               std::string(counter) + " counted " + show(count) +
                   " traces, more than the 2^" + std::to_string(n * k) +
                   " that exist",
               context);
    }
}

void next_only_trace_case(ByteConsumer& bytes) {
    GenerateOptions opts;
    opts.m_fragment = Fragment::NextOnly;
    opts.m_n_atoms = bytes.next(k_trace_atoms) + 1;
    opts.m_constants = true;
    const std::size_t x_budget =
        std::min(k_max_x_depth, k_max_word_bits / opts.m_n_atoms - 1);
    const std::unique_ptr<Node> root = generate(bytes, 5, x_budget, opts);
    const std::size_t depth = x_depth(*root);
    const std::size_t letters = depth + 1;
    // From 0 letters, where LTLf counts none, to three past the X depth.
    const std::size_t k = bytes.next(static_cast<std::uint32_t>(letters + 3));
    const std::size_t n = opts.m_n_atoms;
    const Count truth = k < letters ? enumerate_traces(*root, n, k)
                                    : enumerate_traces(*root, n, letters) *
                                          pow2(n * (k - letters));

    const std::vector<std::string> names =
        atom_names(fuzz::k_atoms.data(), n, nullptr);
    const std::vector<std::string> renamed =
        atom_names(fuzz::k_atoms.data(), n, &bytes);
    const std::string ltl = render(*root, names);
    const std::string ltl_renamed = render(*root, renamed);
    const std::string context =
        "  ltl: " + ltl + "\n  renamed: " + ltl_renamed +
        "\n  atoms: " + std::to_string(n) + "  k: " + std::to_string(k) + "\n";
    expect_count("count_traces", count_ltl(ltl, n, k), truth, context);
    expect_count("count_traces (renamed)", count_ltl(ltl_renamed, n, k), truth,
                 context);
    expect_count("cached_count_traces", cached_count_traces(ltl, n, k), truth,
                 context);
}

void full_ltl_trace_case(ByteConsumer& bytes) {
    GenerateOptions opts;
    opts.m_fragment = Fragment::Full;
    opts.m_n_atoms = bytes.next(k_trace_atoms) + 1;
    opts.m_constants = true;
    const std::unique_ptr<Node> root = generate(bytes, 4, 0, opts);
    const std::size_t n = opts.m_n_atoms;
    const std::size_t k = bytes.next(7);
    const std::vector<std::string> names =
        atom_names(fuzz::k_atoms.data(), n, nullptr);
    const std::vector<std::string> renamed =
        atom_names(fuzz::k_atoms.data(), n, &bytes);
    const std::string ltl = render(*root, names);
    const std::string ltl_renamed = render(*root, renamed);
    const std::string context =
        "  ltl: " + ltl + "\n  renamed: " + ltl_renamed +
        "\n  atoms: " + std::to_string(n) + "  k: " + std::to_string(k) + "\n";
    expect_deterministic(ltl, context);
    const Count count = count_ltl(ltl, n, k);
    expect_within_trace_total("count_traces", count, n, k, context);
    if (n * k <= k_max_word_bits) {
        // Its own key, apart from the X-only case's, so that KNOWN_DEFECTS in
        // scripts/fuzz.py can skip it while Spot's ltlf2dfa miscounts.
        expect_count("count_traces (full LTL)", count,
                     enumerate_traces(*root, n, k), context);
    }
    expect_count("count_traces (renamed)", count_ltl(ltl_renamed, n, k), count,
                 context);
    if (n < k_trace_atoms) {
        expect_count("count_traces (one more free atom)",
                     count_ltl(ltl, n + 1, k), count * pow2(k), context);
    }
}

// ---------------------------------------------------- requirement cases --

constexpr int k_req_depth = 2;
constexpr std::uint32_t k_max_ticks = 6;
// Bounds run from 1 to 10, since the conjunction order holds at every bound.
// semantic_similarity raises a bound below the pair's timing horizon to that
// horizon, so its score matches the counts only from k_min_bound, past every
// horizon: AfterTicks(6) is due at tick 8. With at most five atoms (four plus
// a mode), every count stays below 2^50.
constexpr std::uint32_t k_max_bound = 10;
constexpr std::size_t k_min_bound = k_max_ticks + 2;

Timing fret_timing(ByteConsumer& bytes, const std::string& stop) {
    switch (bytes.next(9)) {
        case 0:
            return timing::immediately();
        case 1:
            return timing::next_timepoint();
        case 2:
            return timing::within_ticks(bytes.next(k_max_ticks) + 1);
        case 3:
            return timing::for_ticks(bytes.next(k_max_ticks) + 1);
        case 4:
            return timing::after_ticks(bytes.next(k_max_ticks + 1));
        case 5:
            return timing::eventually();
        case 6:
            return timing::always();
        case 7:
            return timing::until(Formula(stop));
        default:
            return timing::before(Formula(stop));
    }
}

Scope fret_scope(ByteConsumer& bytes) {
    const auto kind = static_cast<ScopeKind>(bytes.next(8));
    std::string mode = "m";
    if (bytes.next(3) == 0) {
        const std::string drawn = canonical_mode(generate_formula(bytes, 1));
        mode = is_bare_mode(drawn) ? "m" : drawn;
    }
    return kind == ScopeKind::Global ? Scope{} : Scope{kind, mode};
}

Requirement fret_requirement(ByteConsumer& bytes) {
    const Scope scope = fret_scope(bytes);
    const std::string stop = generate_formula(bytes, 1);
    const Timing tim = fret_timing(bytes, stop);
    const ConditionType type =
        bytes.next(2) == 0 ? ConditionType::Continual : ConditionType::Trigger;
    const std::string condition = generate_formula(bytes, k_req_depth);
    const std::string response = generate_formula(bytes, k_req_depth);
    return Requirement(Formula(condition), Formula(response), tim, type,
                       /*weakenable=*/true, /*removed=*/false, scope);
}

// `base` with each field kept or redrawn, so pairs overlap often.
Requirement fret_derive(ByteConsumer& bytes, const Requirement& base) {
    const auto keep_or_draw = [&bytes](const Formula& field) {
        return bytes.next(2) == 0 ? field.to_string()
                                  : generate_formula(bytes, k_req_depth);
    };
    const std::string condition = keep_or_draw(base.m_condition);
    const std::string response = keep_or_draw(base.m_response);
    Timing tim = base.m_timing;
    if (bytes.next(2) == 0) {
        tim = fret_timing(bytes, generate_formula(bytes, 1));
    }
    ConditionType type = base.m_condition_type;
    if (bytes.next(4) == 0) {
        type = type == ConditionType::Trigger ? ConditionType::Continual
                                              : ConditionType::Trigger;
    }
    const Scope scope = bytes.next(2) == 0 ? fret_scope(bytes) : base.m_scope;
    return Requirement(Formula(condition), Formula(response), tim, type,
                       /*weakenable=*/true, /*removed=*/false, scope);
}

void requirement_case(ByteConsumer& bytes) {
    const Requirement first = fret_requirement(bytes);
    const Requirement second = fret_derive(bytes, first);
    const std::size_t k = bytes.next(k_max_bound) + 1;
    const std::size_t n = count_joint_atoms(first, second);
    const std::string ltl = requirement_to_ltl(first);
    const std::string other_ltl = requirement_to_ltl(second);
    const std::string context =
        "  first:  " + first.to_string() + "\n  second: " + second.to_string() +
        "\n  first ltl:  " + ltl + "\n  second ltl: " + other_ltl +
        "\n  atoms: " + std::to_string(n) + "  k: " + std::to_string(k) + "\n";
    const std::string conjunction = "(" + ltl + ") & (" + other_ltl + ")";
    SemanticSimilarityCounts counts{};
    try {
        // Spelt as count_semantic_similarity_terms spells them.
        counts = {cached_count_traces(ltl, n, k),
                  cached_count_traces(other_ltl, n, k),
                  cached_count_traces(conjunction, n, k)};
    } catch (const Ltl2tgbaAbandoned&) {
        return;  // Scored as unknown by design; nothing to compare.
    }
    const std::string with_counts =
        context + "  counts: " + show(counts.m_requirement_count) + ", " +
        show(counts.m_other_requirement_count) + ", conjunction " +
        show(counts.m_conjunction_count) + "\n";
    expect_within_trace_total("first", counts.m_requirement_count, n, k,
                              with_counts);
    expect_within_trace_total("second", counts.m_other_requirement_count, n, k,
                              with_counts);
    expect_within_trace_total("conjunction", counts.m_conjunction_count, n, k,
                              with_counts);
    if (counts.m_conjunction_count > counts.m_requirement_count ||
        counts.m_conjunction_count > counts.m_other_requirement_count) {
        report("conjunction-order",
               "conjunction counted more traces than one of its conjuncts",
               with_counts);
    }
    const double score = semantic_similarity(first, second, k);
    if (!(score >= 0.0 && score <= 1.0)) {
        report("similarity-range",
               "semantic_similarity outside [0, 1]: " + std::to_string(score),
               with_counts);
    }
    const double from_counts = semantic_similarity_from_counts(counts);
    if (k >= k_min_bound && score != from_counts) {
        report("similarity-from-counts",
               "semantic_similarity " + std::to_string(score) +
                   " differs from its counts' " + std::to_string(from_counts),
               with_counts);
    }
    const double self = semantic_similarity(first, first, k);
    if (self != 1.0) {
        report("self-similarity",
               "a requirement against itself scored " + std::to_string(self),
               with_counts);
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 2) {
        return 0;
    }
    fuzz::use_spot_server();
    ByteConsumer bytes(data, size);
    const std::uint32_t mode = bytes.next(8);
    const bool use_ganak = bytes.next(16) == 0;
    return fuzz::run([&] {
        try {
            switch (mode) {
                case 0:
                    propositional_guard_case(bytes, use_ganak);
                    break;
                case 1:
                    dnf_guard_case(bytes, use_ganak);
                    break;
                case 2:
                case 3:
                    next_only_trace_case(bytes);
                    break;
                case 4:
                case 5:
                    full_ltl_trace_case(bytes);
                    break;
                default:
                    requirement_case(bytes);
                    break;
            }
        } catch (const Ltl2tgbaAbandoned&) {
            // A determinisation past its budget: semantic similarity scores it
            // as unknown, so there is no count to compare.
        } catch (const std::exception& error) {
            report("exception", std::string("exception: ") + error.what(), "");
        }
    });
}
