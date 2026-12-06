#include "formula_key.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"
#include "prop_formula/identifier.hpp"

namespace {

std::uint64_t mix(std::uint64_t value) {
    // splitmix64's finaliser.
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

std::uint64_t combine(std::uint64_t seed, std::uint64_t value) {
    return mix(seed ^ mix(value));
}

// FNV-1a, so a kept name hashes alike on every standard library.
std::uint64_t name_hash(const std::string& name) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char letter : name) {
        hash = (hash ^ static_cast<unsigned char>(letter)) * 0x100000001b3ULL;
    }
    return hash;
}

constexpr std::size_t k_kept = static_cast<std::size_t>(-1);

// A formula's tree as visit_post_order meets it, children before parents, so
// the root is last. An atom node refers to its entry in m_atoms, or to k_kept
// for a constant or a name the caller keeps, hashed by name instead.
struct Tree {
    std::vector<Formula::Kind> m_kind;
    std::vector<std::size_t> m_left;
    std::vector<std::size_t> m_right;
    std::vector<std::size_t> m_atom;
    std::vector<std::uint64_t> m_kept_hash;
    std::vector<std::string> m_atoms;
};

bool is_unary(Formula::Kind kind) {
    return kind == Formula::Kind::Not || kind == Formula::Kind::Next ||
           kind == Formula::Kind::Eventually || kind == Formula::Kind::Globally;
}

bool is_chain(Formula::Kind kind) {
    return kind == Formula::Kind::And || kind == Formula::Kind::Or;
}

Tree build_tree(const Formula& formula,
                const std::unordered_set<std::string>& kept) {
    Tree tree;
    std::unordered_map<std::string, std::size_t> index;
    std::vector<std::size_t> stack;
    formula.visit_post_order([&](Formula::Kind kind, const std::string* name) {
        const std::size_t node = tree.m_kind.size();
        tree.m_kind.push_back(kind);
        std::size_t left = 0;
        std::size_t right = 0;
        std::size_t atom = k_kept;
        std::uint64_t kept_hash = 0;
        if (name != nullptr) {
            if (is_constant_atom(*name) || kept.count(*name) != 0) {
                kept_hash = name_hash(*name);
            } else {
                const auto inserted = index.emplace(*name, tree.m_atoms.size());
                if (inserted.second) {
                    tree.m_atoms.push_back(*name);
                }
                atom = inserted.first->second;
            }
        } else if (is_unary(kind)) {
            left = stack.back();
            stack.pop_back();
        } else {
            right = stack.back();
            stack.pop_back();
            left = stack.back();
            stack.pop_back();
        }
        tree.m_left.push_back(left);
        tree.m_right.push_back(right);
        tree.m_atom.push_back(atom);
        tree.m_kept_hash.push_back(kept_hash);
        stack.push_back(node);
    });
    return tree;
}

// Each node's hash given the atoms' colours, blind to atom names. An And or
// Or chain hashes the sum of its operands' mixed hashes, which neither the
// grouping nor the order of the operands changes, and an Iff its two
// operands' alike; the other binaries keep their order.
std::vector<std::uint64_t> shape_hashes(const Tree& tree,
                                        const std::vector<std::size_t>& colour,
                                        std::vector<std::uint64_t>& sums) {
    const std::size_t size = tree.m_kind.size();
    std::vector<std::uint64_t> hash(size);
    sums.assign(size, 0);
    for (std::size_t node = 0; node < size; ++node) {
        const Formula::Kind kind = tree.m_kind[node];
        const auto tag = static_cast<std::uint64_t>(kind);
        const std::size_t left = tree.m_left[node];
        const std::size_t right = tree.m_right[node];
        if (kind == Formula::Kind::Atom) {
            hash[node] = tree.m_atom[node] == k_kept
                             ? tree.m_kept_hash[node]
                             : combine(tag, colour[tree.m_atom[node]]);
        } else if (is_unary(kind)) {
            hash[node] = combine(tag, hash[left]);
        } else if (is_chain(kind)) {
            const auto part = [&](std::size_t child) {
                return tree.m_kind[child] == kind ? sums[child]
                                                  : mix(hash[child]);
            };
            sums[node] = part(left) + part(right);
            hash[node] = combine(tag, sums[node]);
        } else if (kind == Formula::Kind::Iff) {
            hash[node] = combine(tag, mix(hash[left]) + mix(hash[right]));
        } else {
            hash[node] = combine(combine(tag, hash[left]), hash[right]);
        }
    }
    return hash;
}

// Each node's context, from the root down: its parent's context and hash,
// and its side under an operator whose operands are ordered. The links of an
// And or Or chain pass the head's context and hash through, so every operand
// of a chain gets the same context wherever the grouping put it.
std::vector<std::uint64_t> contexts(const Tree& tree,
                                    const std::vector<std::uint64_t>& hash) {
    const std::size_t size = tree.m_kind.size();
    std::vector<std::uint64_t> context(size, 0);
    std::vector<std::uint64_t> head(hash);
    for (std::size_t node = size; node-- > 0;) {
        const Formula::Kind kind = tree.m_kind[node];
        const std::size_t left = tree.m_left[node];
        const std::size_t right = tree.m_right[node];
        if (kind == Formula::Kind::Atom) {
            continue;
        }
        const std::uint64_t base = combine(context[node], head[node]);
        if (is_unary(kind)) {
            context[left] = base;
        } else if (is_chain(kind)) {
            for (const std::size_t child : {left, right}) {
                if (tree.m_kind[child] == kind) {
                    context[child] = context[node];
                    head[child] = head[node];
                } else {
                    context[child] = base;
                }
            }
        } else if (kind == Formula::Kind::Iff) {
            context[left] = base;
            context[right] = base;
        } else {
            context[left] = combine(base, 1);
            context[right] = combine(base, 2);
        }
    }
    return context;
}

// The atoms of @p formula outside @p kept, constants never among them, in an
// order fixed by the formula's shape alone, so that renaming its atoms
// renames this order with them. @p side gives each atom its starting colour.
//
// Colour refinement: an atom's colour is refined by the multiset of the
// contexts it occurs in, until no class splits. Atoms that refinement cannot
// tell apart are ordered by name, which is a choice the key depends on only
// when no automorphism of the formula swaps them: refinement separates every
// atom of a formula that has no such symmetry and is not built to fool it.
std::vector<std::string> invariant_order(
    const Formula& formula, const std::unordered_set<std::string>& kept,
    const std::function<std::size_t(const std::string&)>& side) {
    const Tree tree = build_tree(formula, kept);
    const std::size_t n_atoms = tree.m_atoms.size();
    std::vector<std::size_t> colour(n_atoms);
    for (std::size_t atom = 0; atom < n_atoms; ++atom) {
        colour[atom] = side(tree.m_atoms[atom]);
    }
    std::size_t classes = 0;
    std::vector<std::uint64_t> sums;
    for (std::size_t round = 0; round <= n_atoms; ++round) {
        const std::vector<std::uint64_t> context =
            contexts(tree, shape_hashes(tree, colour, sums));
        std::vector<std::uint64_t> signature(n_atoms, 0);
        for (std::size_t node = 0; node < tree.m_kind.size(); ++node) {
            if (tree.m_kind[node] == Formula::Kind::Atom &&
                tree.m_atom[node] != k_kept) {
                signature[tree.m_atom[node]] += mix(context[node]);
            }
        }
        std::vector<std::uint64_t> keys(n_atoms);
        for (std::size_t atom = 0; atom < n_atoms; ++atom) {
            keys[atom] = combine(colour[atom], signature[atom]);
        }
        std::vector<std::uint64_t> distinct(keys);
        std::sort(distinct.begin(), distinct.end());
        distinct.erase(std::unique(distinct.begin(), distinct.end()),
                       distinct.end());
        for (std::size_t atom = 0; atom < n_atoms; ++atom) {
            colour[atom] = static_cast<std::size_t>(
                std::lower_bound(distinct.begin(), distinct.end(), keys[atom]) -
                distinct.begin());
        }
        if (distinct.size() == classes) {
            break;
        }
        classes = distinct.size();
    }
    std::vector<std::size_t> order(n_atoms);
    for (std::size_t atom = 0; atom < n_atoms; ++atom) {
        order[atom] = atom;
    }
    std::sort(order.begin(), order.end(),
              [&](std::size_t lhs, std::size_t rhs) {
                  return colour[lhs] != colour[rhs]
                             ? colour[lhs] < colour[rhs]
                             : tree.m_atoms[lhs] < tree.m_atoms[rhs];
              });
    std::vector<std::string> names;
    names.reserve(n_atoms);
    for (const std::size_t atom : order) {
        names.push_back(tree.m_atoms[atom]);
    }
    return names;
}

// Formula::to_string of @p formula with every atom in @p map renamed. Done on
// the rendering, in time linear in its length, because rebuilding the formula
// through rewrite_post_order copies a subtree per node, quadratic on the guard
// labels 10^5 operators deep that reach this as cache keys. The rendering
// parenthesises every operand, so an atom is exactly an identifier that opens
// the text or follows a `(` and is not itself followed by one: the operators
// spelled as letters render as `X(`, `F(` and `G(`, or between spaces as
// `) U (`.
std::string rename_atoms(
    const Formula& formula,
    const std::unordered_map<std::string, std::string>& map) {
    const std::string text = formula.to_string();
    std::string out;
    out.reserve(text.size());
    std::size_t position = 0;
    while (position < text.size()) {
        const bool atom_may_start = position == 0 || text[position - 1] == '(';
        if (!atom_may_start || !is_identifier_start(text[position])) {
            out += text[position];
            ++position;
            continue;
        }
        std::size_t end = position;
        while (end < text.size() && is_identifier_char(text[end])) {
            ++end;
        }
        const std::string name = text.substr(position, end - position);
        const auto found = map.find(name);
        const bool is_atom = end == text.size() || text[end] != '(';
        out += is_atom && found != map.end() ? found->second : name;
        position = end;
    }
    return out;
}

// The canonical form of @p formula with its atoms renamed by @p map.
// Renaming reorders the operands canonical() sorted, so the result is
// canonicalised again.
std::string renamed_canonical(
    const Formula& formula,
    const std::unordered_map<std::string, std::string>& map) {
    std::string text = rename_atoms(formula, map);
    const std::optional<Formula> reparsed = Formula::try_parse(text);
    return reparsed ? reparsed->canonical().to_string() : text;
}

// Parsing asserts on a malformed formula rather than reporting one, and these
// keys are an optimisation, so anything unparseable is keyed on itself: a
// missed collapse rather than a crash or a wrong answer. The same holds for a
// formula in a spelling the parser reads differently from its author -- SPOT's
// `Ffk1` lexes here as one atom -- since the reading is deterministic, two
// strings share a key only when they parse to one formula.
std::optional<Formula> try_parse(const std::string& ltl) {
    return ltl.empty() ? std::nullopt : Formula::try_parse(ltl);
}

// One memo per entry point, all append-only, so a reference handed out under
// the lock stays valid after it is released.
std::mutex g_mutex;
std::unordered_map<std::string, std::string> g_canonical;
std::unordered_map<std::string, std::string> g_renamed;
std::unordered_map<std::string, std::string> g_realizability;

const std::string& remember(std::unordered_map<std::string, std::string>& memo,
                            const std::string& key, std::string value) {
    const std::scoped_lock lock(g_mutex);
    return memo.emplace(key, std::move(value)).first->second;
}

}  // namespace

namespace formula_key {

const std::string& canonical(const std::string& ltl) {
    {
        const std::scoped_lock lock(g_mutex);
        const auto found = g_canonical.find(ltl);
        if (found != g_canonical.end()) {
            return found->second;
        }
    }
    const auto parsed = try_parse(ltl);
    return remember(g_canonical, ltl,
                    parsed ? parsed->canonical().to_string() : ltl);
}

const std::string& renamed(const std::string& ltl) {
    {
        const std::scoped_lock lock(g_mutex);
        const auto found = g_renamed.find(ltl);
        if (found != g_renamed.end()) {
            return found->second;
        }
    }
    const auto parsed = try_parse(ltl);
    if (!parsed) {
        return remember(g_renamed, ltl, ltl);
    }
    const Formula canonical_form = parsed->canonical();
    const std::vector<std::string> order = invariant_order(
        canonical_form, {}, [](const std::string&) { return 0; });
    std::unordered_map<std::string, std::string> forward;
    forward.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        forward.emplace(order[i], "fk" + std::to_string(i));
    }
    return remember(g_renamed, ltl, renamed_canonical(canonical_form, forward));
}

std::vector<std::string> renaming(const std::string& ltl) {
    const auto parsed = try_parse(ltl);
    if (!parsed) {
        return {};
    }
    return invariant_order(parsed->canonical(), {},
                           [](const std::string&) { return 0; });
}

const std::string& realizability(const std::string& ltl,
                                 const std::vector<std::string>& inputs,
                                 const std::vector<std::string>& outputs) {
    // The declared lists are constant across a run, so their sizes are all the
    // memo key needs of them.
    const std::string memo_key = ltl + "\x1f" + std::to_string(inputs.size()) +
                                 "\x1f" + std::to_string(outputs.size());
    {
        const std::scoped_lock lock(g_mutex);
        const auto found = g_realizability.find(memo_key);
        if (found != g_realizability.end()) {
            return found->second;
        }
    }
    const auto parsed = try_parse(ltl);
    if (!parsed) {
        return remember(g_realizability, memo_key, ltl);
    }
    const Formula canonical_form = parsed->canonical();
    const std::unordered_set<std::string> input_set(inputs.begin(),
                                                    inputs.end());
    const std::unordered_set<std::string> output_set(outputs.begin(),
                                                     outputs.end());
    // An atom in neither list keeps its name. Renaming it would let it
    // collide with a signal of a side it does not belong to, which is the
    // one thing this partition is here to prevent.
    std::unordered_set<std::string> kept;
    canonical_form.visit_post_order(
        [&](Formula::Kind /*kind*/, const std::string* name) {
            if (name != nullptr && input_set.count(*name) == 0 &&
                output_set.count(*name) == 0) {
                kept.insert(*name);
            }
        });
    const std::vector<std::string> order = invariant_order(
        canonical_form, kept, [&input_set](const std::string& name) {
            return input_set.count(name) != 0 ? 1 : 2;
        });
    std::unordered_map<std::string, std::string> forward;
    std::size_t n_inputs = 0;
    std::size_t n_outputs = 0;
    for (const std::string& name : order) {
        if (input_set.count(name) != 0) {
            forward.emplace(name, "fi" + std::to_string(n_inputs++));
        } else {
            forward.emplace(name, "fo" + std::to_string(n_outputs++));
        }
    }
    // The declared signals the formula never mentions are interchangeable
    // among themselves, so their count is all the key needs of them -- but it
    // does need it, since they are part of the alphabet ltlsynt plays over and
    // two formulae over different alphabets can differ in realizability.
    return remember(g_realizability, memo_key,
                    renamed_canonical(canonical_form, forward) + "|" +
                        std::to_string(inputs.size() - n_inputs) + "|" +
                        std::to_string(outputs.size() - n_outputs));
}

}  // namespace formula_key
