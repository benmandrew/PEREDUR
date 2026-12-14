#include "formula_key.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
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
    const std::size_t size = formula.n_subformulae();
    tree.m_kind.reserve(size);
    tree.m_left.reserve(size);
    tree.m_right.reserve(size);
    tree.m_atom.reserve(size);
    tree.m_kept_hash.reserve(size);
    // Views of the names in @p formula, which outlives the walk.
    std::unordered_map<std::string_view, std::size_t> index;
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

// Refines @p colour, each atom's class, by the multiset of the contexts the
// atom occurs in, until no class splits. Classes are renumbered by their
// hashes, never by atom names, so renaming the atoms renames the result with
// them. Returns the number of classes and adds the nodes visited to @p work.
std::size_t refine(const Tree& tree, std::vector<std::size_t>& colour,
                   std::size_t& work) {
    const std::size_t n_atoms = colour.size();
    std::size_t classes = 0;
    std::vector<std::uint64_t> sums;
    for (std::size_t round = 0; round <= n_atoms; ++round) {
        work += tree.m_kind.size();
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
    return classes;
}

// The atoms sorted by class, ties broken by name.
std::vector<std::size_t> order_by_colour(
    const Tree& tree, const std::vector<std::size_t>& colour) {
    std::vector<std::size_t> order(colour.size());
    for (std::size_t atom = 0; atom < order.size(); ++atom) {
        order[atom] = atom;
    }
    std::sort(order.begin(), order.end(),
              [&](std::size_t lhs, std::size_t rhs) {
                  return colour[lhs] != colour[rhs]
                             ? colour[lhs] < colour[rhs]
                             : tree.m_atoms[lhs] < tree.m_atoms[rhs];
              });
    return order;
}

// The key of an ordering of the atoms: the formula with entry i of the order
// renamed after position i.
using Render = std::function<std::string(const std::vector<std::string>&)>;

// Nodes visited, summed over refinement rounds and leaf renderings, before
// the search gives up and ties are broken by name. A formula that refinement
// splits completely never searches; the budget only bounds a symmetric one.
constexpr std::size_t k_search_work = std::size_t{1} << 18U;

// Above this many atoms ties are broken by name without a search, since even
// the first leaf costs one refinement per atom.
constexpr std::size_t k_search_max_atoms = 16;

// Individualisation-refinement, as in canonical graph labelling. Where
// refinement leaves a class of two or more atoms, each atom of the first
// such class in turn is given a class of its own and the colouring refined
// again, down to leaves where every class is a singleton. Each leaf orders
// the atoms; the key is the smallest leaf key. No step looks at a name, so
// the set of leaf keys, and so the key, is the same for every renaming.
//
// The search prunes as nauty does against its first leaf: a leaf with the
// first leaf's key gives an automorphism, and where that automorphism fixes
// the path the two leaves share and maps the first leaf's next step onto
// this one's, the subtree this leaf is in repeats one already searched.
class Search {
   public:
    Search(const Tree& tree, const Render& render)
        : m_tree(tree), m_render(render) {}

    // The best leaf's order, or an empty vector if the budget ran out.
    std::vector<std::size_t> run(std::vector<std::size_t> colour) {
        visit(std::move(colour));
        return m_exhausted ? std::vector<std::size_t>{} : m_best_order;
    }

   private:
    // Searches the subtree below the current path and returns the depth to
    // resume at, which is the current depth unless a leaf pruned an
    // ancestor's child.
    std::size_t visit(std::vector<std::size_t> colour) {
        const std::size_t depth = m_path.size();
        const std::size_t n_atoms = colour.size();
        if (refine(m_tree, colour, m_work) == n_atoms) {
            return leaf(colour);
        }
        std::vector<std::size_t> count(n_atoms, 0);
        for (const std::size_t each : colour) {
            ++count[each];
        }
        std::size_t target = 0;
        while (count[target] < 2) {
            ++target;
        }
        for (std::size_t atom = 0; atom < n_atoms; ++atom) {
            if (colour[atom] != target) {
                continue;
            }
            if (m_work > k_search_work) {
                m_exhausted = true;
            }
            if (m_exhausted) {
                return 0;
            }
            std::vector<std::size_t> child(colour);
            child[atom] = n_atoms;  // a class no atom has after refinement
            m_path.push_back(atom);
            const std::size_t resume = visit(std::move(child));
            m_path.pop_back();
            if (resume < depth) {
                return resume;
            }
        }
        return depth;
    }

    std::size_t leaf(const std::vector<std::size_t>& colour) {
        const std::size_t depth = m_path.size();
        const std::vector<std::size_t> order = order_by_colour(m_tree, colour);
        std::vector<std::string> names;
        names.reserve(order.size());
        for (const std::size_t atom : order) {
            names.push_back(m_tree.m_atoms[atom]);
        }
        std::string key = m_render(names);
        m_work += m_tree.m_kind.size();
        if (m_first_path.empty()) {
            m_first_path = m_path;
            m_first_order = order;
            m_first_key = key;
            m_best_order = order;
            m_best_key = std::move(key);
            return depth;
        }
        if (key < m_best_key) {
            m_best_order = order;
            m_best_key = key;
        }
        if (key != m_first_key) {
            return depth;
        }
        // The automorphism taking the first leaf onto this one.
        std::vector<std::size_t> image(order.size());
        for (std::size_t position = 0; position < order.size(); ++position) {
            image[m_first_order[position]] = order[position];
        }
        std::size_t split = 0;
        while (split < depth && split < m_first_path.size() &&
               m_path[split] == m_first_path[split]) {
            if (image[m_path[split]] != m_path[split]) {
                return depth;
            }
            ++split;
        }
        return split < depth && split < m_first_path.size() &&
                       image[m_first_path[split]] == m_path[split]
                   ? split
                   : depth;
    }

    const Tree& m_tree;
    const Render& m_render;
    std::size_t m_work = 0;
    bool m_exhausted = false;
    std::vector<std::size_t> m_path;
    std::vector<std::size_t> m_first_path;
    std::vector<std::size_t> m_first_order;
    std::string m_first_key;
    std::vector<std::size_t> m_best_order;
    std::string m_best_key;
};

// The atoms of @p formula outside @p kept, constants never among them, in an
// order fixed by the formula's shape alone, so that renaming its atoms
// renames this order with them. @p side gives each atom its starting colour,
// and @p render the key of an order, the smallest of which the search keeps.
//
// Colour refinement separates every atom of a formula that has no symmetry
// and is not built to fool it, and then the order costs one refinement.
// Otherwise `Search` breaks the ties. Past its budget, or above
// k_search_max_atoms, the ties are broken by name, so two renamings of such
// a formula may get different keys: a missed cache hit, never a wrong one.
std::vector<std::string> invariant_order(
    const Formula& formula, const std::unordered_set<std::string>& kept,
    const std::function<std::size_t(const std::string&)>& side,
    const Render& render) {
    const Tree tree = build_tree(formula, kept);
    const std::size_t n_atoms = tree.m_atoms.size();
    std::vector<std::size_t> colour(n_atoms);
    for (std::size_t atom = 0; atom < n_atoms; ++atom) {
        colour[atom] = side(tree.m_atoms[atom]);
    }
    std::size_t work = 0;
    std::vector<std::size_t> order;
    if (refine(tree, colour, work) < n_atoms && n_atoms <= k_search_max_atoms) {
        order = Search(tree, render).run(colour);
    }
    if (order.empty()) {
        order = order_by_colour(tree, colour);
    }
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
    // Reassigned per identifier, so a name allocates only when it is longer
    // than every one before it.
    std::string name;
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
        name.assign(text, position, end - position);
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
    const std::string text = rename_atoms(formula, map);
    const std::optional<Formula> reparsed = Formula::try_parse(text);
    return reparsed ? reparsed->canonical().to_string() : text;
}

// @p formula with entry i of @p order renamed to `fk<i>`.
std::string numbered_key(const Formula& formula,
                         const std::vector<std::string>& order) {
    std::unordered_map<std::string, std::string> forward;
    forward.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        forward.emplace(order[i], "fk" + std::to_string(i));
    }
    return renamed_canonical(formula, forward);
}

// @p formula with the inputs of @p order renamed to `fi<i>` and the rest to
// `fo<i>`, each side numbered in order. Counts the inputs in @p n_inputs.
std::string partitioned_key(const Formula& formula,
                            const std::vector<std::string>& order,
                            const std::unordered_set<std::string>& inputs,
                            std::size_t& n_inputs) {
    std::unordered_map<std::string, std::string> forward;
    n_inputs = 0;
    std::size_t n_outputs = 0;
    for (const std::string& name : order) {
        if (inputs.count(name) != 0) {
            forward.emplace(name, "fi" + std::to_string(n_inputs++));
        } else {
            forward.emplace(name, "fo" + std::to_string(n_outputs++));
        }
    }
    return renamed_canonical(formula, forward);
}

std::size_t one_side(const std::string& /*name*/) { return 0; }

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
    const auto render =
        [&canonical_form](const std::vector<std::string>& order) {
            return numbered_key(canonical_form, order);
        };
    return remember(
        g_renamed, ltl,
        render(invariant_order(canonical_form, {}, one_side, render)));
}

std::vector<std::string> renaming(const std::string& ltl) {
    const auto parsed = try_parse(ltl);
    if (!parsed) {
        return {};
    }
    const Formula canonical_form = parsed->canonical();
    return invariant_order(
        canonical_form, {}, one_side,
        [&canonical_form](const std::vector<std::string>& order) {
            return numbered_key(canonical_form, order);
        });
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
        canonical_form, kept,
        [&input_set](const std::string& name) {
            return input_set.count(name) != 0 ? std::size_t{1} : std::size_t{2};
        },
        [&](const std::vector<std::string>& each) {
            std::size_t unused = 0;
            return partitioned_key(canonical_form, each, input_set, unused);
        });
    std::size_t n_inputs = 0;
    const std::string key =
        partitioned_key(canonical_form, order, input_set, n_inputs);
    const std::size_t n_outputs = order.size() - n_inputs;
    // The declared signals the formula never mentions are interchangeable
    // among themselves, so their count is all the key needs of them -- but it
    // does need it, since they are part of the alphabet ltlsynt plays over and
    // two formulae over different alphabets can differ in realizability.
    return remember(g_realizability, memo_key,
                    key + "|" + std::to_string(inputs.size() - n_inputs) + "|" +
                        std::to_string(outputs.size() - n_outputs));
}

}  // namespace formula_key
