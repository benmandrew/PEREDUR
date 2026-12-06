#include <cassert>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"

using prop_formula_internal::append_arena;
using prop_formula_internal::is_unary_node;
using prop_formula_internal::Node;
using prop_formula_internal::NodeType;
using prop_formula_internal::walk_post_order;

// The rewritten formula is built on one arena, each operand a contiguous run
// with its root last, as Formula::Builder lays it out. A node costs only
// itself, and the callback sees it as a view of that run, so a walk whose
// callback never copies its subtree is linear in the formula's size. Building
// each node with make_unary/make_binary instead copied both operands at every
// level, O(n * d) on a formula n nodes and d deep.
//
// The callback runs when its node finishes, in post-order, so a callback that
// draws from a RandomSource draws in the order the recursive walk did.
Formula Formula::rewrite_subtrees(
    const SubtreeCallback& rewrite_callback) const {
    if (!rewrite_callback) {
        return *this;
    }
    std::vector<Node> nodes;
    nodes.reserve(m_impl->m_nodes.size());
    // Index in nodes where each finished operand starts.
    std::vector<std::size_t> starts;
    walk_post_order(m_impl->m_nodes, [&](const Node& node) {
        if (node.m_type == NodeType::Atom) {
            starts.push_back(nodes.size());
            nodes.push_back(Node{NodeType::Atom, node.m_variable, 0, 0});
        } else if (is_unary_node(node.m_type)) {
            nodes.push_back(Node{node.m_type, "", nodes.size() - 1, 0});
        } else {
            const std::size_t right_start = starts.back();
            starts.pop_back();
            nodes.push_back(
                Node{node.m_type, "", right_start - 1, nodes.size() - 1});
        }
        std::optional<Formula> replacement =
            rewrite_callback(Subtree(&nodes, starts.back(), nodes.size() - 1));
        if (replacement.has_value()) {
            nodes.resize(starts.back());
            (void)append_arena(nodes, replacement->m_impl->m_nodes);
        }
    });
    assert(starts.size() == 1 && starts.back() == 0);
    return from_node_arena(std::move(nodes));
}

// Each subtree is copied out for the callback, so this costs the sum of the
// subtree sizes; rewrite_subtrees avoids that where the callback can work on
// a view.
Formula Formula::rewrite_post_order(
    const RewriteCallback& rewrite_callback) const {
    if (!rewrite_callback) {
        return *this;
    }
    return rewrite_subtrees(
        [&rewrite_callback](const Subtree& subtree) -> std::optional<Formula> {
            return rewrite_callback(subtree.formula());
        });
}

void Formula::visit_post_order(const VisitCallback& visit) const {
    walk_post_order(m_impl->m_nodes, [&visit](const Node& node) {
        visit(node.m_type,
              node.m_type == NodeType::Atom ? &node.m_variable : nullptr);
    });
}

// The nodes before the site's run and after it keep their order, so the
// result is the arena that rebuilding every ancestor with make_unary and
// make_binary gives. Nodes after the run point either before it, which is
// unchanged, or at its root or later, which moves by the change in size.
Formula Formula::replace(const Subtree& site,
                         const Formula& replacement) const {
    const std::vector<Node>& nodes = m_impl->m_nodes;
    assert(site.m_nodes == &nodes);
    const std::vector<Node>& inserted = replacement.m_impl->m_nodes;
    std::vector<Node> result;
    result.reserve(nodes.size() - site.size() + inserted.size());
    result.insert(result.end(), nodes.begin(),
                  nodes.begin() + static_cast<std::ptrdiff_t>(site.m_start));
    (void)append_arena(result, inserted);
    const std::size_t new_root = result.size() - 1;
    const auto moved = [&site, new_root](std::size_t index) {
        return index < site.m_root ? index : index - site.m_root + new_root;
    };
    for (std::size_t index = site.m_root + 1; index < nodes.size(); ++index) {
        Node node = nodes[index];
        if (is_unary_node(node.m_type)) {
            node.m_left = moved(node.m_left);
        } else if (node.m_type != NodeType::Atom) {
            node.m_left = moved(node.m_left);
            node.m_right = moved(node.m_right);
        }
        result.push_back(std::move(node));
    }
    return from_node_arena(std::move(result));
}
