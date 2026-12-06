#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"
#include "prop_formula.hpp"

namespace {

using prop_formula_internal::is_binary_node;
using prop_formula_internal::is_unary_node;
using prop_formula_internal::Node;
using prop_formula_internal::NodeType;

// Collects, left to right, the roots of the operands of the maximal chain of
// @p kind under @p root, so that `a & (b & c)` and `(a & b) & c` yield the same
// three operands. Only And and Or are flattened; see Formula::canonical for why
// Iff is not. On an explicit stack, since a chain can be 10^5 operands long.
std::vector<std::size_t> chain_operands(const std::vector<Node>& nodes,
                                        std::size_t root, NodeType kind) {
    std::vector<std::size_t> operands;
    std::vector<std::size_t> stack{root};
    while (!stack.empty()) {
        const std::size_t index = stack.back();
        stack.pop_back();
        const Node& node = nodes[index];
        if (node.m_type == kind) {
            stack.push_back(node.m_right);
            stack.push_back(node.m_left);
        } else {
            operands.push_back(index);
        }
    }
    return operands;
}

using Arena = std::vector<Node>;

// A canonical form, held as one node of a tree in a pool shared by every form
// rather than as an arena of its own. An arena puts a node's left operand
// before its right, so a form whose large operand sorts second could only be
// built by copying that operand, and a nested `r | X(r | X(...))` copied its
// whole tail at every level. In the pool a form costs the one node it adds,
// and the arena is written once, at the end. Forms still order as their
// arenas would.
struct Form {
    NodeType m_type = NodeType::Atom;
    const std::string* m_variable = nullptr;  // an atom's name, else null
    std::size_t m_left = 0;
    std::size_t m_right = 0;
    std::size_t m_size = 0;  // nodes in the form's arena
};

using Pool = std::vector<Form>;

// One node of a form's arena, as the standalone arena would hold it.
struct Emitted {
    NodeType m_type = NodeType::Atom;
    const std::string* m_variable = nullptr;
    std::size_t m_left = 0;
    std::size_t m_right = 0;
};

struct WalkFrame {
    std::size_t m_id = 0;
    std::size_t m_offset = 0;  // arena index of the subtree's first node
    bool m_expanded = false;
};

// Buffers one canonical() call reuses, so that a comparison or a chain does
// not allocate its own: the sort in canonical_chain compares O(n log n) times.
struct Scratch {
    std::vector<WalkFrame> m_left_walk;
    std::vector<WalkFrame> m_right_walk;
    std::vector<std::size_t> m_operands;
    std::vector<std::size_t> m_chain_stack;
};

// Walks a form's arena in arena order, so that two forms are compared, and the
// result written, without building the arenas in between. On an explicit
// stack, since a form can be as deep as the formula; the caller lends it.
class ArenaWalk {
   public:
    ArenaWalk(const Pool& pool, std::size_t root, std::vector<WalkFrame>& stack)
        : m_pool(pool), m_stack(stack) {
        m_stack.clear();
        m_stack.push_back(WalkFrame{root, 0, false});
    }

    bool next(Emitted& out) {
        while (!m_stack.empty()) {
            const WalkFrame frame = m_stack.back();
            const Form& form = m_pool[frame.m_id];
            if (form.m_type != NodeType::Atom && !frame.m_expanded) {
                m_stack.back().m_expanded = true;
                if (is_binary_node(form.m_type)) {
                    m_stack.push_back(WalkFrame{
                        form.m_right,
                        frame.m_offset + m_pool[form.m_left].m_size, false});
                }
                m_stack.push_back(
                    WalkFrame{form.m_left, frame.m_offset, false});
                continue;
            }
            m_stack.pop_back();
            out = Emitted{form.m_type, form.m_variable, 0, 0};
            if (form.m_type != NodeType::Atom) {
                const std::size_t left_size = m_pool[form.m_left].m_size;
                out.m_left = frame.m_offset + left_size - 1;
                if (is_binary_node(form.m_type)) {
                    out.m_right = frame.m_offset + left_size +
                                  m_pool[form.m_right].m_size - 1;
                }
            }
            return true;
        }
        return false;
    }

   private:
    const Pool& m_pool;
    std::vector<WalkFrame>& m_stack;
};

const std::string& variable_of(const Emitted& node) {
    static const std::string k_empty;
    return node.m_variable == nullptr ? k_empty : *node.m_variable;
}

// Three-way comparison of two forms' arenas, as std::vector<Node> compares
// them under Node's operator<: node by node, a prefix first.
int compare_forms(const Pool& pool, std::size_t lhs, std::size_t rhs,
                  Scratch& scratch) {
    if (lhs == rhs) {
        return 0;
    }
    ArenaWalk left_walk(pool, lhs, scratch.m_left_walk);
    ArenaWalk right_walk(pool, rhs, scratch.m_right_walk);
    Emitted left{};
    Emitted right{};
    while (true) {
        const bool has_left = left_walk.next(left);
        const bool has_right = right_walk.next(right);
        if (!has_left || !has_right) {
            return static_cast<int>(has_left) - static_cast<int>(has_right);
        }
        if (left.m_type != right.m_type) {
            return left.m_type < right.m_type ? -1 : 1;
        }
        const int variable = variable_of(left).compare(variable_of(right));
        if (variable != 0) {
            return variable < 0 ? -1 : 1;
        }
        if (left.m_left != right.m_left) {
            return left.m_left < right.m_left ? -1 : 1;
        }
        if (left.m_right != right.m_right) {
            return left.m_right < right.m_right ? -1 : 1;
        }
    }
}

// Adds an operator node over forms already in the pool; @p right is ignored
// for a unary @p type.
std::size_t add_form(Pool& pool, NodeType type, std::size_t left,
                     std::size_t right) {
    std::size_t size = 1 + pool[left].m_size;
    if (is_binary_node(type)) {
        size += pool[right].m_size;
    }
    pool.push_back(Form{type, nullptr, left, right, size});
    return pool.size() - 1;
}

// Canonical operands of a chain head, from their canonical forms, flattened
// again since a canonical operand can itself be a chain of the same kind:
// `!!(a & b)` comes back as an And. Then sorted and deduplicated, and rebuilt
// as a left-leaning chain, matching how the parser associates, so that
// parse(render(canonical(f))) is canonical(f) rather than a re-association of
// it.
std::size_t canonical_chain(Pool& pool, NodeType kind,
                            const std::vector<std::size_t>& forms,
                            Scratch& scratch) {
    std::vector<std::size_t>& operands = scratch.m_operands;
    std::vector<std::size_t>& stack = scratch.m_chain_stack;
    operands.clear();
    for (const std::size_t form : forms) {
        stack.push_back(form);
        while (!stack.empty()) {
            const std::size_t node = stack.back();
            stack.pop_back();
            if (pool[node].m_type == kind) {
                stack.push_back(pool[node].m_right);
                stack.push_back(pool[node].m_left);
            } else {
                operands.push_back(node);
            }
        }
    }
    std::sort(operands.begin(), operands.end(),
              [&pool, &scratch](std::size_t lhs, std::size_t rhs) {
                  return compare_forms(pool, lhs, rhs, scratch) < 0;
              });
    operands.erase(
        std::unique(operands.begin(), operands.end(),
                    [&pool, &scratch](std::size_t lhs, std::size_t rhs) {
                        return compare_forms(pool, lhs, rhs, scratch) == 0;
                    }),
        operands.end());
    std::size_t chain = operands.front();
    for (std::size_t i = 1; i < operands.size(); ++i) {
        chain = add_form(pool, kind, chain, operands[i]);
    }
    return chain;
}

// Canonical form of a unary node over its operand's canonical form.
std::size_t canonical_unary(Pool& pool, NodeType kind, std::size_t inner) {
    // !!phi -> phi. The other three unary kinds have no such fold: X X phi is a
    // genuinely different formula, and G G phi / F F phi belong to simplify(),
    // which is a rewriter rather than a normal form.
    if (kind == NodeType::Not && pool[inner].m_type == NodeType::Not) {
        return pool[inner].m_left;
    }
    return add_form(pool, kind, inner, 0);
}

// Canonical form of a binary node other than an And/Or chain head. And, Or
// and Iff are the commutative ones, whose operand order carries no meaning;
// Implies and the three temporal binaries keep theirs.
std::size_t canonical_binary(Pool& pool, NodeType kind, std::size_t left,
                             std::size_t right, Scratch& scratch) {
    // Iff is commutative and associative, but not idempotent -- `a <-> a` is
    // the constant true rather than `a` -- so its operands are ordered and
    // neither flattened nor deduplicated. Deduplicating there would change
    // what the formula says.
    const bool ordered =
        kind != NodeType::Iff || compare_forms(pool, right, left, scratch) >= 0;
    const std::size_t first = ordered ? left : right;
    const std::size_t second = ordered ? right : left;
    return add_form(pool, kind, first, second);
}

// The arena of the form at @p root.
Arena write_arena(const Pool& pool, std::size_t root, Scratch& scratch) {
    Arena nodes;
    nodes.reserve(pool[root].m_size);
    ArenaWalk walk(pool, root, scratch.m_left_walk);
    Emitted node{};
    while (walk.next(node)) {
        nodes.push_back(
            Node{node.m_type, variable_of(node), node.m_left, node.m_right});
    }
    return nodes;
}

// Marks, from the root down, the nodes whose canonical form is needed: each
// operator's operands, but of an And/Or chain only the head and its operands,
// never the links between, whose operands it records in @p chains.
std::vector<bool> needed_nodes(const Arena& nodes,
                               std::vector<std::vector<std::size_t>>& chains) {
    std::vector<bool> needed(nodes.size(), false);
    needed.back() = true;
    for (std::size_t index = nodes.size(); index-- > 0;) {
        if (!needed[index]) {
            continue;
        }
        const Node& node = nodes[index];
        if (node.m_type == NodeType::And || node.m_type == NodeType::Or) {
            chains[index] = chain_operands(nodes, index, node.m_type);
            for (const std::size_t operand : chains[index]) {
                needed[operand] = true;
            }
        } else if (is_unary_node(node.m_type)) {
            needed[node.m_left] = true;
        } else if (is_binary_node(node.m_type)) {
            needed[node.m_left] = true;
            needed[node.m_right] = true;
        }
    }
    return needed;
}

}  // namespace

// Bottom-up over the arena rather than by recursion, which a formula 10^5
// operators deep overflowed. Every child sits below its parent in an arena, so
// one pass downwards marks the nodes whose canonical form is needed and one
// pass upwards computes them, each from its operands' forms. The result is
// what the recursive definition gave: canonicalisation is pure, so the order
// the forms are computed in is immaterial. Forms are compared as Formula
// compares their arenas.
//
// The whole of an And/Or chain at once. Canonicalising each link would
// flatten, sort and rebuild every operand below at each level of a
// left-leaning chain, n^2 operand copies for n conjuncts. Sorting and
// deduplicating a union does not depend on how it was grouped, so the result
// is the one the per-level rebuild gave.
Formula Formula::canonical() const {
    const Arena& nodes = m_impl->m_nodes;
    if (nodes.back().m_type == NodeType::Atom) {
        return *this;
    }
    std::vector<std::vector<std::size_t>> chains(nodes.size());
    const std::vector<bool> needed = needed_nodes(nodes, chains);
    Pool pool;
    pool.reserve(nodes.size());
    // The pool id of each needed node's canonical form.
    std::vector<std::size_t> forms(nodes.size(), 0);
    Scratch scratch;
    std::vector<std::size_t> operands;
    for (std::size_t index = 0; index < nodes.size(); ++index) {
        if (!needed[index]) {
            continue;
        }
        const Node& node = nodes[index];
        if (node.m_type == NodeType::Atom) {
            pool.push_back(Form{NodeType::Atom, &node.m_variable, 0, 0, 1});
            forms[index] = pool.size() - 1;
        } else if (is_unary_node(node.m_type)) {
            forms[index] =
                canonical_unary(pool, node.m_type, forms[node.m_left]);
        } else if (node.m_type == NodeType::And ||
                   node.m_type == NodeType::Or) {
            operands.clear();
            for (const std::size_t operand : chains[index]) {
                operands.push_back(forms[operand]);
            }
            forms[index] =
                canonical_chain(pool, node.m_type, operands, scratch);
        } else {
            forms[index] =
                canonical_binary(pool, node.m_type, forms[node.m_left],
                                 forms[node.m_right], scratch);
        }
    }
    return from_node_arena(write_arena(pool, forms.back(), scratch));
}
