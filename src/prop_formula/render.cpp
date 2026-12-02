#include <cassert>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"

namespace prop_formula_internal {

namespace {

std::string unary_operator_symbol(NodeType type) {
    switch (type) {
        case NodeType::Not:
            return "!";
        case NodeType::Next:
            return "X";
        case NodeType::Eventually:
            return "F";
        case NodeType::Globally:
            return "G";
        case NodeType::Variable:
        case NodeType::And:
        case NodeType::Or:
        case NodeType::Implies:
        case NodeType::Iff:
        case NodeType::Until:
        case NodeType::Release:
        case NodeType::WeakUntil:
            break;
    }
    assert(false);
    __builtin_unreachable();
}

std::string binary_operator_symbol(NodeType type) {
    switch (type) {
        case NodeType::And:
            return "&";
        case NodeType::Or:
            return "|";
        case NodeType::Implies:
            return "->";
        case NodeType::Iff:
            return "<->";
        case NodeType::Until:
            return "U";
        case NodeType::Release:
            return "R";
        case NodeType::WeakUntil:
            return "W";
        case NodeType::Variable:
        case NodeType::Not:
        case NodeType::Next:
        case NodeType::Eventually:
        case NodeType::Globally:
            break;
    }
    assert(false);
    __builtin_unreachable();
}

}  // namespace

// Every operand is parenthesised unconditionally, so the rendering carries no
// precedence assumptions that the parser would have to agree with.
//
// Written into one string from an explicit stack of pending pieces, each
// either a node still to render or literal text, rather than by recursion:
// a formula parsed from a tool's output can be 10^5 operators deep.
std::string node_to_string(const std::vector<Node>& nodes, std::size_t index) {
    struct Piece {
        std::size_t m_index = 0;
        std::string m_text;
        bool m_is_text = false;
    };
    std::string out;
    std::vector<Piece> pending{Piece{index, "", false}};
    const auto text = [](std::string literal) {
        return Piece{0, std::move(literal), true};
    };
    while (!pending.empty()) {
        Piece piece = std::move(pending.back());
        pending.pop_back();
        if (piece.m_is_text) {
            out += piece.m_text;
            continue;
        }
        const Node& node = nodes[piece.m_index];
        if (node.m_type == NodeType::Variable) {
            out += node.m_variable;
            continue;
        }
        // Pushed in reverse, so they come off in reading order.
        if (is_unary_node(node.m_type)) {
            pending.push_back(text(")"));
            pending.push_back(Piece{node.m_left, "", false});
            out += unary_operator_symbol(node.m_type) + "(";
            continue;
        }
        assert(is_binary_node(node.m_type));
        pending.push_back(text(")"));
        pending.push_back(Piece{node.m_right, "", false});
        pending.push_back(
            text(") " + binary_operator_symbol(node.m_type) + " ("));
        pending.push_back(Piece{node.m_left, "", false});
        out += "(";
    }
    return out;
}

}  // namespace prop_formula_internal

std::string Formula::to_string() const {
    if (m_impl->m_nodes.empty()) {
        return "";
    }

    return prop_formula_internal::node_to_string(m_impl->m_nodes,
                                                 m_impl->m_nodes.size() - 1);
}
