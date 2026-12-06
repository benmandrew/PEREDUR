#include <cassert>
#include <cstddef>
#include <string>
#include <vector>

#include "internal.hpp"

namespace prop_formula_internal {

namespace {

// The text before a unary node's operand.
const char* unary_operator_prefix(NodeType type) {
    switch (type) {
        case NodeType::Not:
            return "!(";
        case NodeType::Next:
            return "X(";
        case NodeType::Eventually:
            return "F(";
        case NodeType::Globally:
            return "G(";
        case NodeType::Atom:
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

// The text between a binary node's operands.
const char* binary_operator_infix(NodeType type) {
    switch (type) {
        case NodeType::And:
            return ") & (";
        case NodeType::Or:
            return ") | (";
        case NodeType::Implies:
            return ") -> (";
        case NodeType::Iff:
            return ") <-> (";
        case NodeType::Until:
            return ") U (";
        case NodeType::Release:
            return ") R (";
        case NodeType::WeakUntil:
            return ") W (";
        case NodeType::Atom:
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
// either a node still to render or a literal, rather than by recursion: a
// formula parsed from a tool's output can be 10^5 operators deep. Every
// literal is a constant, so a piece allocates nothing.
std::string node_to_string(const std::vector<Node>& nodes, std::size_t index) {
    // A node still to render, or the literal m_text when that is set.
    struct Piece {
        std::size_t m_index = 0;
        const char* m_text = nullptr;
    };
    std::string out;
    // A node adds at most seven characters besides an atom's name.
    out.reserve(8 * (index + 1));
    std::vector<Piece> pending{Piece{index, nullptr}};
    while (!pending.empty()) {
        const Piece piece = pending.back();
        pending.pop_back();
        if (piece.m_text != nullptr) {
            out += piece.m_text;
            continue;
        }
        const Node& node = nodes[piece.m_index];
        if (node.m_type == NodeType::Atom) {
            out += node.m_variable;
            continue;
        }
        // Pushed in reverse, so they come off in reading order.
        if (is_unary_node(node.m_type)) {
            pending.push_back(Piece{0, ")"});
            pending.push_back(Piece{node.m_left, nullptr});
            out += unary_operator_prefix(node.m_type);
            continue;
        }
        assert(is_binary_node(node.m_type));
        pending.push_back(Piece{0, ")"});
        pending.push_back(Piece{node.m_right, nullptr});
        pending.push_back(Piece{0, binary_operator_infix(node.m_type)});
        pending.push_back(Piece{node.m_left, nullptr});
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
