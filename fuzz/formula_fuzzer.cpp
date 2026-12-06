// libFuzzer target for the formula layer and the cache keys built on it. A
// wrong rewrite changes what a repair says, and a key that joins two formulae
// a cache must keep apart hands one of them the other's verdict, count or
// automaton; neither shows in any output.
//
// Each input decodes into a formula `f`, propositional or temporal, and three
// relatives: `s`, `f` with And/Or/Iff operands swapped, And/Or chains
// re-associated, operands duplicated and double negations added; `n`, the
// same moves plus a bijective renaming of the atoms; and `g`, a fresh formula.
// Every check below rests on a claim in include/prop_formula.hpp,
// include/formula_key.hpp, src/prop_formula/ or "Cache keys" in
// docs/dev/performance.md:
//
//   round trip     parse(to_string(x)) == x, for parsed and for built
//                  formulae (transform.cpp keeps the parser's arena layout)
//   rebuild        rewrite_post_order with no replacement returns x, and
//                  visit_post_order meets the nodes in the same order
//   simplify       simplify(x) is equivalent to x
//   double neg     remove_double_negation(x) is equivalent to x and has none
//   canonical      equivalent to x, same atoms (ganak.cpp relies on that),
//                  idempotent, parse(render(c)) == c, and equal for f and s
//   keys           canonical(a) == canonical(b) implies a == b in meaning;
//                  renamed(a) == renamed(b) implies a bijection on the atoms
//                  makes them equivalent; renamed(f) == renamed(n)
//   Tseitin        to_dimacs(x) has as many models as x, the constants counted
//                  as atoms, as the encoder treats them
//   similarity     in [0, 1], symmetric, 1 on itself; shared <= either size
//   order          a == b iff neither a < b nor b < a; equal ones hash equal
//
// Propositional equivalence is a truth table over at most six atoms and the
// two constants, so it runs at in-process speed. Under a constant semantics
// "true" and "false" are the constants, as simplify() and Spot read them;
// under a free one they are two more atoms, as canonical() and the Tseitin
// encoder read them, and every purely syntactic transformation must preserve
// both. A temporal case checks the syntactic claims always and asks Spot
// (fuzz::decide_valid) for the semantic ones on one in eight.
//
// The completeness claims (canonical_complete: canonical equal for f and s;
// renamed_invariant: renamed equal for f and n) protect cache hit rates, not
// answers. PEREDUR_FUZZ_FORMULA_SKIP takes a comma-separated list of check
// names, the first argument of each violation(), to turn off, so a known miss
// does not stop the search for an unsound one. renamed_invariant fails today:
// canonical() sorts operands by name before renamed() renames them, so
// `w | false` and `a0 | false` get different keys.
//
// formula_key memoises every string it sees for the life of the process, so a
// long run grows; run with a raised -rss_limit_mb.

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "fuzz_support.hpp"
#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"

namespace {

using fuzz::ByteConsumer;
using Kind = Formula::Kind;
// Eight columns: six atoms and the two constants.
using TruthTable = std::bitset<256>;
using AtomMap = std::map<std::string, std::string>;

// Names an atom may take after renaming, besides k_atoms themselves. The fk
// ones are the names renamed() itself assigns; the rest sort before, between
// or after the default atoms.
constexpr std::array<const char*, 6> k_rename_pool = {"fk0", "fk1", "fk10",
                                                      "a0",  "p_1", "zz"};

constexpr std::size_t k_columns = 8;
constexpr std::size_t k_max_atoms = k_columns - 2;

// Column i of the truth table: row j is set when bit i of j is.
const std::array<TruthTable, k_columns>& variables() {
    static const std::array<TruthTable, k_columns> k_variables = [] {
        std::array<TruthTable, k_columns> out;
        for (std::size_t column = 0; column < k_columns; ++column) {
            for (std::size_t row = 0; row < out[column].size(); ++row) {
                out[column][row] = ((row >> column) & 1U) != 0;
            }
        }
        return out;
    }();
    return k_variables;
}

bool enabled(const char* check) {
    static const std::string k_skip = [] {
        const char* env = std::getenv("PEREDUR_FUZZ_FORMULA_SKIP");
        return env == nullptr ? std::string() : "," + std::string(env) + ",";
    }();
    if (k_skip.empty()) {
        return true;
    }
    // Keyed on the literal's address, so a check costs no allocation.
    static std::map<const char*, bool> k_answers;
    const auto found = k_answers.find(check);
    if (found != k_answers.end()) {
        return found->second;
    }
    const bool answer =
        k_skip.find("," + std::string(check) + ",") == std::string::npos;
    k_answers.emplace(check, answer);
    return answer;
}

[[noreturn]] void violation(const char* check, const std::string& detail) {
    std::cerr << "formula contract broken: " << check << "\n" << detail << "\n";
    std::abort();
}

std::string show(const char* label, const Formula& formula) {
    return std::string("  ") + label + ": " + formula.to_string() + "\n";
}

// The atoms of @p formula, sorted, with or without the two constants. A visit
// rather than collect_atoms (prop_formula/atoms.hpp), whose walk copies a
// subtree per node.
std::vector<std::string> atoms_with_constants(const Formula& formula) {
    std::set<std::string> found;
    formula.visit_post_order([&found](Kind, const std::string* name) {
        if (name != nullptr) {
            found.insert(*name);
        }
    });
    return {found.begin(), found.end()};
}

std::vector<std::string> atoms_of(const Formula& formula) {
    std::vector<std::string> atoms = atoms_with_constants(formula);
    atoms.erase(std::remove_if(atoms.begin(), atoms.end(), is_constant_atom),
                atoms.end());
    return atoms;
}

// Truth table of a propositional formula. @p columns gives each non-constant
// atom's column; under the free semantics the constants take the last two.
TruthTable truth_table(const Formula& formula,
                       const std::map<std::string, TruthTable>& columns,
                       bool free_constants) {
    std::vector<TruthTable> stack;
    formula.visit_post_order([&](Kind kind, const std::string* name) {
        if (name != nullptr) {
            if (*name == "true") {
                stack.push_back(free_constants ? variables()[k_max_atoms]
                                               : TruthTable().set());
            } else if (*name == "false") {
                stack.push_back(free_constants ? variables()[k_max_atoms + 1]
                                               : TruthTable());
            } else {
                stack.push_back(columns.at(*name));
            }
            return;
        }
        const TruthTable right = stack.back();
        stack.pop_back();
        if (kind == Kind::Not) {
            stack.push_back(~right);
            return;
        }
        const TruthTable left = stack.back();
        stack.pop_back();
        switch (kind) {
            case Kind::And:
                stack.push_back(left & right);
                break;
            case Kind::Or:
                stack.push_back(left | right);
                break;
            case Kind::Implies:
                stack.push_back(~left | right);
                break;
            case Kind::Iff:
                stack.push_back(~(left ^ right));
                break;
            default:
                violation("truth_table",
                          "temporal node in " + formula.to_string());
        }
    });
    return stack.back();
}

// Columns for the atoms of @p atoms, in order.
std::map<std::string, TruthTable> columns_for(
    const std::vector<std::string>& atoms) {
    std::map<std::string, TruthTable> columns;
    for (std::size_t i = 0; i < atoms.size(); ++i) {
        columns.emplace(atoms[i], variables()[i]);
    }
    return columns;
}

// Whether @p lhs and @p rhs agree, both propositional. Atoms are the union of
// both sides', at most six by construction.
bool prop_equivalent(const Formula& lhs, const Formula& rhs,
                     bool free_constants) {
    std::vector<std::string> atoms = atoms_of(lhs);
    for (const std::string& name : atoms_of(rhs)) {
        if (std::find(atoms.begin(), atoms.end(), name) == atoms.end()) {
            atoms.push_back(name);
        }
    }
    if (atoms.size() > k_max_atoms) {
        violation("prop_equivalent", "more than six atoms over\n" +
                                         show("lhs", lhs) + show("rhs", rhs));
    }
    const auto columns = columns_for(atoms);
    return truth_table(lhs, columns, free_constants) ==
           truth_table(rhs, columns, free_constants);
}

void check_valid(const char* check, const std::string& ltl,
                 const std::string& context) {
    const fuzz::Decision decision = fuzz::decide_valid(ltl);
    if (decision == fuzz::Decision::Valid) {
        return;
    }
    violation(check, std::string(decision == fuzz::Decision::Invalid
                                     ? "  refuted by ltlfilt\n"
                                     : "  ltlfilt could not decide\n") +
                         context + "  checked: " + ltl);
}

// The equivalence claim @p check, decided by a truth table on a propositional
// pair and by Spot on a temporal one when @p use_spot; a temporal pair is
// otherwise left alone.
void check_equivalent(const char* check, const Formula& lhs, const Formula& rhs,
                      bool free_constants, bool use_spot) {
    if (!enabled(check)) {
        return;
    }
    if (lhs.is_propositional() && rhs.is_propositional()) {
        if (!prop_equivalent(lhs, rhs, free_constants)) {
            violation(
                check,
                std::string(free_constants ? "  (constants as atoms)\n" : "") +
                    show("before", lhs) + show("after", rhs));
        }
        return;
    }
    if (use_spot) {
        check_valid(check,
                    "(" + lhs.to_string() + ") <-> (" + rhs.to_string() + ")",
                    show("before", lhs) + show("after", rhs));
    }
}

Formula reparse(const char* check, const std::string& text) {
    const std::optional<Formula> parsed = Formula::try_parse(text);
    if (!parsed) {
        violation(check, "  does not parse: " + text);
    }
    return *parsed;
}

// ------------------------------------------------------------ generation --

Formula negate(const Formula& formula) {
    return Formula::make_unary(Kind::Not, formula);
}

bool is_chain_kind(Kind kind) { return kind == Kind::And || kind == Kind::Or; }

constexpr std::size_t k_max_duplicated = 15;

// @p formula moved by the steps canonical() is documented to absorb, with
// every atom in @p rename renamed. Each step draws its own byte, and fires on
// a nonzero value: a spent input reads zeros, and would otherwise double
// every node.
Formula perturb(const Formula& formula, ByteConsumer& bytes,
                const AtomMap& rename) {
    Formula out;
    if (const std::optional<std::string> name = formula.atom_name()) {
        const auto found = rename.find(*name);
        out = Formula::make_atom(found == rename.end() ? *name : found->second);
    } else if (const std::optional<Formula> child = formula.unary_child()) {
        const Formula moved = perturb(*child, bytes, rename);
        out = Formula::make_unary(formula.kind(), moved);
    } else if (const auto children = formula.binary_children()) {
        const Kind kind = formula.kind();
        Formula left = perturb(children->first, bytes, rename);
        Formula right = perturb(children->second, bytes, rename);
        if ((is_chain_kind(kind) || kind == Kind::Iff) && bytes.next(2) == 1) {
            std::swap(left, right);
        }
        const auto inner = left.binary_children();
        if (is_chain_kind(kind) && left.kind() == kind && inner &&
            bytes.next(3) == 2) {
            // (a k b) k c  ->  a k (b k c)
            right = Formula::make_binary(kind, inner->second, right);
            left = inner->first;
        }
        // Small operands only: duplicating a left-leaning chain's prefix at
        // every link would double the formula per link.
        if (is_chain_kind(kind) && left.n_subformulae() <= k_max_duplicated &&
            bytes.next(8) == 7) {
            left = Formula::make_binary(kind, left, left);
        }
        out = Formula::make_binary(kind, left, right);
    }
    if (bytes.next(8) == 7) {
        out = negate(negate(out));
    }
    return out;
}

// A bijection from k_atoms onto names drawn from k_rename_pool.
AtomMap draw_renaming(ByteConsumer& bytes) {
    std::vector<std::string> pool(k_rename_pool.begin(), k_rename_pool.end());
    for (const char* atom : fuzz::k_atoms) {
        pool.emplace_back(atom);
    }
    AtomMap rename;
    for (const char* atom : fuzz::k_atoms) {
        const std::size_t pick =
            bytes.next(static_cast<std::uint32_t>(pool.size()));
        rename.emplace(atom, pool[pick]);
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(pick));
    }
    return rename;
}

Formula rename_atoms(const Formula& formula, const AtomMap& rename) {
    return formula.rewrite_post_order(
        [&rename](const Formula& node) -> std::optional<Formula> {
            const std::optional<std::string> name = node.atom_name();
            if (!name) {
                return std::nullopt;
            }
            const auto found = rename.find(*name);
            if (found == rename.end()) {
                return std::nullopt;
            }
            return Formula::make_atom(found->second);
        });
}

constexpr int k_depth = 5;

// A formula as text: one from the shared generators, or a long chain of small
// ones under one operator, for the flattening in canonical().
std::string generate(ByteConsumer& bytes, bool temporal) {
    if (bytes.next(6) != 5) {
        return temporal ? fuzz::generate_ltl(bytes, k_depth)
                        : fuzz::generate_formula(bytes, k_depth);
    }
    const char* join = bytes.next(2) == 0 ? ") & (" : ") | (";
    const std::size_t length = bytes.next(24) + 2;
    std::string out = "(";
    for (std::size_t i = 0; i < length; ++i) {
        if (i != 0) {
            out += join;
        }
        out += temporal ? fuzz::generate_ltl(bytes, 2)
                        : fuzz::generate_formula(bytes, 2);
    }
    out += ")";
    return out;
}

// --------------------------------------------------------------- checks --

void check_round_trip(const Formula& formula) {
    if (!enabled("round_trip")) {
        return;
    }
    const std::string text = formula.to_string();
    if (!(reparse("round_trip", text) == formula)) {
        violation("round_trip", "  parse(to_string(x)) != x for " + text);
    }
}

void check_rebuild(const Formula& formula) {
    if (!enabled("rebuild")) {
        return;
    }
    const Formula rebuilt = formula.rewrite_post_order(
        [](const Formula&) -> std::optional<Formula> { return std::nullopt; });
    if (!(rebuilt == formula)) {
        violation("rebuild", show("x", formula) + show("rebuilt", rebuilt));
    }
    std::vector<Kind> rewrite_order;
    (void)formula.rewrite_post_order(
        [&rewrite_order](const Formula& node) -> std::optional<Formula> {
            rewrite_order.push_back(node.kind());
            return std::nullopt;
        });
    std::vector<Kind> visit_order;
    formula.visit_post_order([&visit_order](Kind kind, const std::string*) {
        visit_order.push_back(kind);
    });
    if (rewrite_order != visit_order ||
        visit_order.size() != formula.n_subformulae()) {
        violation("visit_order",
                  show("x", formula) +
                      "  visit_post_order and rewrite_post_order disagree");
    }
}

void check_no_double_negation(const Formula& before, const Formula& after) {
    if (!enabled("double_negation")) {
        return;
    }
    bool previous_not = false;
    bool found = false;
    // In post-order a unary node directly follows its operand's root.
    after.visit_post_order([&](Kind kind, const std::string*) {
        found = found || (previous_not && kind == Kind::Not);
        previous_not = kind == Kind::Not;
    });
    if (found) {
        violation("double_negation", show("before", before) +
                                         show("after", after) +
                                         "  a ! is left over a !");
    }
}

// Everything that concerns one formula on its own.
void check_one(const Formula& formula, bool use_spot) {
    check_round_trip(formula);
    check_rebuild(formula);

    Formula simplified = formula;
    simplified.simplify();
    check_round_trip(simplified);
    check_equivalent("simplify", formula, simplified, false, use_spot);

    Formula stripped = formula;
    stripped.remove_double_negation();
    check_round_trip(stripped);
    check_no_double_negation(formula, stripped);
    check_equivalent("remove_double_negation", formula, stripped, true,
                     use_spot);

    const Formula canonical = formula.canonical();
    check_round_trip(canonical);
    check_equivalent("canonical_equivalent", formula, canonical, true,
                     use_spot);
    if (enabled("canonical_atoms") &&
        atoms_with_constants(formula) != atoms_with_constants(canonical)) {
        violation("canonical_atoms",
                  show("x", formula) + show("canonical", canonical));
    }
    if (enabled("canonical_idempotent") &&
        !(canonical.canonical() == canonical)) {
        violation("canonical_idempotent",
                  show("x", formula) + show("canonical", canonical) +
                      show("again", canonical.canonical()));
    }
    const std::string key = formula_key::canonical(formula.to_string());
    if (enabled("canonical_key") && key != canonical.to_string()) {
        violation("canonical_key", show("x", formula) + "  key: " + key);
    }
    reparse("renamed_reparses", formula_key::renamed(formula.to_string()));
}

// Counts the models of a DIMACS CNF, branching on the variables in order and
// pruning a branch as soon as a clause whose highest variable is the one just
// set is false. Tseitin numbers an operator after its operands, so each
// auxiliary is fixed by its definition and one branch of it dies at once.
using ClausesByTop = std::vector<std::vector<std::vector<int>>>;

// The clauses of a DIMACS CNF, grouped by their highest variable.
ClausesByTop parse_dimacs(const std::string& dimacs, const Formula& source) {
    std::istringstream input(dimacs);
    std::string p_token;
    std::string cnf_token;
    int n_variables = 0;
    std::size_t n_clauses = 0;
    input >> p_token >> cnf_token >> n_variables >> n_clauses;
    if (p_token != "p" || cnf_token != "cnf" || n_variables <= 0) {
        violation("tseitin", show("x", source) + "  bad header:\n" + dimacs);
    }
    ClausesByTop by_top(static_cast<std::size_t>(n_variables) + 1);
    std::size_t read = 0;
    std::vector<int> clause;
    int literal = 0;
    while (input >> literal) {
        if (literal == 0) {
            int top = 0;
            for (const int lit : clause) {
                top = std::max(top, std::abs(lit));
            }
            if (clause.empty() || top > n_variables) {
                violation("tseitin", show("x", source) +
                                         "  clause out of range:\n" + dimacs);
            }
            by_top[static_cast<std::size_t>(top)].push_back(clause);
            clause.clear();
            ++read;
            continue;
        }
        clause.push_back(literal);
    }
    if (read != n_clauses || !clause.empty()) {
        violation("tseitin", show("x", source) +
                                 "  clause count disagrees with header:\n" +
                                 dimacs);
    }
    return by_top;
}

bool satisfied(const std::vector<int>& clause, const std::vector<bool>& value) {
    return std::any_of(clause.begin(), clause.end(), [&value](int lit) {
        return value[static_cast<std::size_t>(std::abs(lit))] == (lit > 0);
    });
}

std::uint64_t count_dimacs(const std::string& dimacs, const Formula& source) {
    const ClausesByTop by_top = parse_dimacs(dimacs, source);
    const int n_variables = static_cast<int>(by_top.size()) - 1;
    std::vector<bool> value(static_cast<std::size_t>(n_variables) + 1, false);
    std::uint64_t models = 0;
    std::vector<std::pair<int, int>> stack{{1, 0}};
    // Iterative depth-first search: (variable, next value to try).
    while (!stack.empty()) {
        auto& [variable, next] = stack.back();
        if (next > 1) {
            stack.pop_back();
            continue;
        }
        value[static_cast<std::size_t>(variable)] = next == 1;
        ++next;
        const auto& clauses = by_top[static_cast<std::size_t>(variable)];
        const bool consistent =
            std::all_of(clauses.begin(), clauses.end(),
                        [&value](const std::vector<int>& cls) {
                            return satisfied(cls, value);
                        });
        if (!consistent) {
            continue;
        }
        if (variable == n_variables) {
            ++models;
        } else {
            stack.emplace_back(variable + 1, 0);
        }
    }
    return models;
}

void check_tseitin(const Formula& formula) {
    if (!enabled("tseitin") || !formula.is_propositional()) {
        return;
    }
    const std::vector<std::string> atoms = atoms_of(formula);
    const std::vector<std::string> all = atoms_with_constants(formula);
    const TruthTable table =
        truth_table(formula, columns_for(atoms), /*free_constants=*/true);
    // The table runs over every column; the CNF over the atoms it mentions.
    const std::uint64_t expected =
        static_cast<std::uint64_t>(table.count()) >> (k_columns - all.size());
    const std::uint64_t counted = count_dimacs(formula.to_dimacs(), formula);
    if (counted != expected) {
        violation("tseitin", show("x", formula) +
                                 "  truth table: " + std::to_string(expected) +
                                 " models, CNF: " + std::to_string(counted));
    }
}

void check_similarity(const Formula& lhs, const Formula& rhs) {
    if (!enabled("similarity")) {
        return;
    }
    const double forward = lhs.syntactic_similarity(rhs);
    const double backward = rhs.syntactic_similarity(lhs);
    const std::size_t shared = lhs.shared_subformulae(rhs);
    const bool bad =
        forward < 0.0 || forward > 1.0 || forward != backward ||
        shared != rhs.shared_subformulae(lhs) ||
        shared > std::min(lhs.n_subformulae(), rhs.n_subformulae()) ||
        (shared == 0) != (forward == 0.0) ||
        lhs.syntactic_similarity(lhs) != 1.0 ||
        lhs.shared_subformulae(lhs) != lhs.n_subformulae();
    if (bad) {
        violation("similarity", show("a", lhs) + show("b", rhs) +
                                    "  sim(a,b) = " + std::to_string(forward) +
                                    ", sim(b,a) = " + std::to_string(backward) +
                                    ", shared = " + std::to_string(shared));
    }
}

void check_order(const Formula& lhs, const Formula& rhs) {
    if (!enabled("order")) {
        return;
    }
    const bool equal = lhs == rhs;
    const bool less = lhs < rhs;
    const bool greater = rhs < lhs;
    if (equal != (!less && !greater) || (less && greater) ||
        (equal && lhs.hash() != rhs.hash())) {
        violation("order", show("a", lhs) + show("b", rhs));
    }
}

// The non-constant atoms in order of first appearance in the canonical form,
// the order renamed() numbers them in.
std::vector<std::string> first_appearance(const Formula& formula) {
    std::vector<std::string> order;
    formula.canonical().visit_post_order(
        [&order](Kind, const std::string* name) {
            if (name != nullptr && !is_constant_atom(*name) &&
                std::find(order.begin(), order.end(), *name) == order.end()) {
                order.push_back(*name);
            }
        });
    return order;
}

// renamed(a) == renamed(b): some bijection between their atoms makes them
// equivalent, the constants left alone and counted as atoms, as ganak counts
// them. Every bijection is tried on a propositional pair; a temporal one is
// put to Spot under the bijection renamed() itself implies.
void check_renamed_collision(const Formula& lhs, const Formula& rhs,
                             bool use_spot) {
    const std::string context = show("a", lhs) + show("b", rhs) + "  key: " +
                                formula_key::renamed(lhs.to_string()) + "\n";
    const std::vector<std::string> left = atoms_of(lhs);
    std::vector<std::string> right = atoms_of(rhs);
    if (left.size() != right.size() ||
        atoms_with_constants(lhs).size() != atoms_with_constants(rhs).size()) {
        violation("renamed_sound", context + "  atom counts differ");
    }
    if (lhs.is_propositional() && rhs.is_propositional()) {
        const std::map<std::string, TruthTable> right_columns =
            columns_for(right);
        const TruthTable target =
            truth_table(rhs, right_columns, /*free_constants=*/true);
        do {
            std::map<std::string, TruthTable> columns;
            for (std::size_t i = 0; i < left.size(); ++i) {
                columns.emplace(left[i], right_columns.at(right[i]));
            }
            if (truth_table(lhs, columns, true) == target) {
                return;
            }
        } while (std::next_permutation(right.begin(), right.end()));
        violation("renamed_sound",
                  context + "  no bijection makes them equivalent");
    }
    if (!use_spot || lhs.is_propositional() != rhs.is_propositional()) {
        return;
    }
    const std::vector<std::string> from = first_appearance(lhs);
    const std::vector<std::string> onto = first_appearance(rhs);
    AtomMap bijection;
    for (std::size_t i = 0; i < from.size() && i < onto.size(); ++i) {
        bijection.emplace(from[i], onto[i]);
    }
    const Formula moved = rename_atoms(lhs, bijection);
    check_valid("renamed_sound",
                "(" + moved.to_string() + ") <-> (" + rhs.to_string() + ")",
                context);
}

// Two formulae and the keys they share. The soundness claims fire only on a
// collision; @p complete_canonical and @p complete_renamed demand one.
void check_pair(const Formula& lhs, const Formula& rhs, bool use_spot,
                bool complete_canonical, bool complete_renamed) {
    check_order(lhs, rhs);
    check_order(lhs.canonical(), rhs.canonical());
    check_similarity(lhs, rhs);

    const std::string& lhs_canonical = formula_key::canonical(lhs.to_string());
    const std::string& rhs_canonical = formula_key::canonical(rhs.to_string());
    if (lhs_canonical == rhs_canonical) {
        if (enabled("canonical_sound") &&
            atoms_with_constants(lhs) != atoms_with_constants(rhs)) {
            violation("canonical_sound", show("a", lhs) + show("b", rhs) +
                                             "  same key, different atoms");
        }
        check_equivalent("canonical_sound", lhs, rhs, true, use_spot);
    } else if (complete_canonical && enabled("canonical_complete")) {
        violation("canonical_complete", show("a", lhs) + show("b", rhs) +
                                            "  key a: " + lhs_canonical +
                                            "\n  key b: " + rhs_canonical);
    }

    const std::string& lhs_renamed = formula_key::renamed(lhs.to_string());
    const std::string& rhs_renamed = formula_key::renamed(rhs.to_string());
    if (lhs_renamed == rhs_renamed) {
        if (enabled("renamed_sound")) {
            check_renamed_collision(lhs, rhs, use_spot);
        }
    } else if (complete_renamed && enabled("renamed_invariant")) {
        violation("renamed_invariant", show("a", lhs) + show("b", rhs) +
                                           "  key a: " + lhs_renamed +
                                           "\n  key b: " + rhs_renamed);
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 2) {
        return 0;
    }
    ByteConsumer bytes(data, size);
    bytes.draw_atom_count(2, k_max_atoms);
    // Spot only on a nonzero byte, so a spent input stays in process.
    const bool temporal = bytes.next(4) == 3;
    const bool use_spot = temporal && bytes.next(8) == 7;

    const std::string text = generate(bytes, temporal);
    const Formula formula = reparse("generated", text);
    const Formula shuffled = perturb(formula, bytes, {});
    const AtomMap renaming = draw_renaming(bytes);
    const Formula renamed = perturb(formula, bytes, renaming);
    const Formula fresh = reparse("generated", generate(bytes, temporal));

    // The keys take strings, so the generator's own spelling goes in too.
    if (formula_key::canonical(text) !=
            formula_key::canonical(formula.to_string()) &&
        enabled("canonical_key")) {
        violation("canonical_key",
                  "  spelling: " + text + "\n" + show("printed", formula));
    }

    for (const Formula* each : {&formula, &shuffled, &renamed, &fresh}) {
        check_one(*each, use_spot);
        check_tseitin(*each);
        check_tseitin(each->canonical());
    }
    check_pair(formula, shuffled, use_spot, /*complete_canonical=*/true,
               /*complete_renamed=*/true);
    check_pair(formula, renamed, use_spot, false, /*complete_renamed=*/true);
    check_pair(formula, fresh, use_spot, false, false);
    check_pair(shuffled, renamed, use_spot, false, true);
    return 0;
}
