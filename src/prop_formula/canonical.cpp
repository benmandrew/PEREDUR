#include <algorithm>
#include <cstddef>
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

// Canonical operands of a chain head, from their canonical forms, flattened
// again since a canonical operand can itself be a chain of the same kind:
// `!!(a & b)` comes back as an And. Then sorted and deduplicated, and rebuilt
// as a left-leaning chain, matching how the parser associates, so that
// parse(render(canonical(f))) is canonical(f) rather than a re-association of
// it. Appended in place: the same arena make_binary would build link by link,
// without copying the growing chain at every link.
Arena canonical_chain(NodeType kind, std::vector<Arena> forms) {
    std::vector<Arena> operands;
    for (Arena& form : forms) {
        const std::size_t root = form.size() - 1;
        if (form[root].m_type != kind) {
            operands.push_back(std::move(form));
            continue;
        }
        for (const std::size_t part : chain_operands(form, root, kind)) {
            operands.push_back(
                prop_formula_internal::extract_subtree(form, part));
        }
    }
    std::sort(operands.begin(), operands.end());
    operands.erase(std::unique(operands.begin(), operands.end()),
                   operands.end());
    Arena chain = std::move(operands.front());
    for (std::size_t i = 1; i < operands.size(); ++i) {
        prop_formula_internal::append_binary_arena(chain, kind, operands[i]);
    }
    return chain;
}

// Canonical form of a unary node over its operand's canonical form.
Arena canonical_unary(NodeType kind, const Arena& inner) {
    // !!phi -> phi. The other three unary kinds have no such fold: X X phi is a
    // genuinely different formula, and G G phi / F F phi belong to simplify(),
    // which is a rewriter rather than a normal form.
    if (kind == NodeType::Not && inner.back().m_type == NodeType::Not) {
        return prop_formula_internal::extract_subtree(inner,
                                                      inner.back().m_left);
    }
    return prop_formula_internal::build_unary_arena(kind, inner);
}

// Canonical form of a binary node other than an And/Or chain head. And, Or
// and Iff are the commutative ones, whose operand order carries no meaning;
// Implies and the three temporal binaries keep theirs.
Arena canonical_binary(NodeType kind, const Arena& left, const Arena& right) {
    // Iff is commutative and associative, but not idempotent -- `a <-> a` is
    // the constant true rather than `a` -- so its operands are ordered and
    // neither flattened nor deduplicated. Deduplicating there would change
    // what the formula says.
    const bool ordered = kind != NodeType::Iff || !(right < left);
    const Arena& first = ordered ? left : right;
    const Arena& second = ordered ? right : left;
    return prop_formula_internal::build_binary_arena(kind, first, second);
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
// the forms are computed in is immaterial. Forms are arenas, compared as
// Formula compares them.
//
// The whole of an And/Or chain at once. Canonicalising each link would
// flatten, sort and rebuild every operand below at each level of a
// left-leaning chain, n^2 operand copies for n conjuncts. Sorting and
// deduplicating a union does not depend on how it was grouped, so the result
// is the one the per-level rebuild gave.
Formula Formula::canonical() const {
    const Arena& nodes = m_impl->m_nodes;
    if (nodes.back().m_type == NodeType::Variable) {
        return *this;
    }
    std::vector<std::vector<std::size_t>> chains(nodes.size());
    const std::vector<bool> needed = needed_nodes(nodes, chains);
    // A form is moved out when its one parent reads it, so no more of them are
    // alive at once than the recursion held.
    std::vector<Arena> forms(nodes.size());
    for (std::size_t index = 0; index < nodes.size(); ++index) {
        if (!needed[index]) {
            continue;
        }
        const Node& node = nodes[index];
        if (node.m_type == NodeType::Variable) {
            forms[index] = {Node{NodeType::Variable, node.m_variable, 0, 0}};
        } else if (is_unary_node(node.m_type)) {
            forms[index] = canonical_unary(node.m_type, forms[node.m_left]);
            forms[node.m_left] = Arena{};
        } else if (node.m_type == NodeType::And ||
                   node.m_type == NodeType::Or) {
            std::vector<Arena> operands;
            operands.reserve(chains[index].size());
            for (const std::size_t operand : chains[index]) {
                operands.push_back(std::move(forms[operand]));
            }
            forms[index] = canonical_chain(node.m_type, std::move(operands));
        } else {
            forms[index] = canonical_binary(node.m_type, forms[node.m_left],
                                            forms[node.m_right]);
            forms[node.m_left] = Arena{};
            forms[node.m_right] = Arena{};
        }
    }
    return from_node_arena(std::move(forms.back()));
}
