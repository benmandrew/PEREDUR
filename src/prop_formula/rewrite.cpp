#include <cassert>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"

namespace {

using prop_formula_internal::is_binary_node;
using prop_formula_internal::is_unary_node;
using prop_formula_internal::Node;
using prop_formula_internal::node_type_to_kind;
using prop_formula_internal::NodeType;

// Both walks below keep their own stack rather than recursing. A formula's
// depth is unbounded where it comes from a tool: one ltl2tgba guard label on
// SYNTCOMP's jarvis-gideon is a flat disjunction about 105,000 nodes deep, and
// the recursive walk overflowed a 16 MiB worker stack on it.
//
// A frame is visited twice: first to schedule its children, then, once they
// are done, to finish the node itself. The right child is pushed before the
// left so the left subtree finishes first, which keeps the order the callback
// sees identical to the recursive walk's.
struct Frame {
    std::size_t m_index = 0;
    bool m_children_done = false;
};

template <typename Finish>
void walk_post_order(const std::vector<Node>& nodes, Finish&& finish) {
    std::vector<Frame> stack{{nodes.size() - 1, false}};
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        const Node& node = nodes[frame.m_index];
        if (frame.m_children_done || node.m_type == NodeType::Variable) {
            finish(node);
            continue;
        }
        stack.push_back({frame.m_index, true});
        if (is_unary_node(node.m_type)) {
            stack.push_back({node.m_left, false});
        } else {
            assert(is_binary_node(node.m_type));
            stack.push_back({node.m_right, false});
            stack.push_back({node.m_left, false});
        }
    }
}

}  // namespace

// Each rewritten child is held in a local of its own rather than passed
// straight into make_unary/make_binary: a rewrite callback may draw from the
// RandomSource, argument evaluation order is unspecified, and gcc and clang
// pick opposite orders, so inlining the calls would stop a seed reproducing
// across compilers (8d1f9bd). The explicit stack keeps that sequencing: each
// callback runs when its node finishes, in post-order.
Formula Formula::rewrite_post_order(
    const RewriteCallback& rewrite_callback) const {
    if (!rewrite_callback) {
        return *this;
    }

    std::vector<Formula> done;
    walk_post_order(m_impl->m_nodes, [&](const Node& node) {
        const Formula::Kind kind = node_type_to_kind(node.m_type);
        Formula rewritten_subtree;
        if (node.m_type == NodeType::Variable) {
            rewritten_subtree = Formula::make_atom(node.m_variable);
        } else if (is_unary_node(node.m_type)) {
            const Formula child = std::move(done.back());
            done.pop_back();
            rewritten_subtree = Formula::make_unary(kind, child);
        } else {
            const Formula right = std::move(done.back());
            done.pop_back();
            const Formula left = std::move(done.back());
            done.pop_back();
            rewritten_subtree = Formula::make_binary(kind, left, right);
        }
        std::optional<Formula> replacement =
            rewrite_callback(rewritten_subtree);
        done.push_back(replacement.has_value() ? std::move(*replacement)
                                               : std::move(rewritten_subtree));
    });
    assert(done.size() == 1);
    return std::move(done.back());
}

void Formula::visit_post_order(const VisitCallback& visit) const {
    walk_post_order(m_impl->m_nodes, [&visit](const Node& node) {
        visit(node_type_to_kind(node.m_type),
              node.m_type == NodeType::Variable ? &node.m_variable : nullptr);
    });
}
