#include <cassert>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"

// Formulae are built and taken apart directly on the node arena, never by
// rendering a string and reparsing it. Temporal formulae have no string round
// trip at all, since the propositional parser cannot read temporal syntax back
// — including a propositional operator over a temporal operand, e.g. !(X p).
// Propositional ones do, but the arena built here is byte-identical to the
// parser's layout (verified against the propositional test suite), which
// matters because Formula::hash and operator< compare the arena itself (see
// core.cpp). Everything below preserves that layout; the individual functions
// do not restate it.

namespace prop_formula_internal {

// Appends a unary node of @p type over @p child's arena, producing a new arena
// with the root last. Child indices in the source arena are unchanged (the
// child keeps positions [0, child.size)); the new root points at the old root.
std::vector<Node> build_unary_arena(NodeType type,
                                    const std::vector<Node>& child) {
    assert(!child.empty());
    std::vector<Node> nodes = child;
    const std::size_t child_root = nodes.size() - 1;
    nodes.push_back(Node{type, "", child_root, 0});
    return nodes;
}

// Appends @p right's arena to @p nodes, whose last node is the left operand,
// then a binary node of @p type over the two roots. The right arena's internal
// child indices are shifted by the left arena's size; leaf (Variable) indices
// stay 0.
void append_binary_arena(std::vector<Node>& nodes, NodeType type,
                         const std::vector<Node>& right) {
    assert(!nodes.empty() && !right.empty());
    const std::size_t offset = nodes.size();
    const std::size_t left_root = offset - 1;
    for (Node node : right) {
        if (is_unary_node(node.m_type)) {
            node.m_left += offset;
        } else if (is_binary_node(node.m_type)) {
            node.m_left += offset;
            node.m_right += offset;
        }
        nodes.push_back(node);
    }
    const std::size_t right_root = nodes.size() - 1;
    nodes.push_back(Node{type, "", left_root, right_root});
}

// Concatenates @p left and @p right arenas and appends a binary node of
// @p type.
std::vector<Node> build_binary_arena(NodeType type,
                                     const std::vector<Node>& left,
                                     const std::vector<Node>& right) {
    assert(!left.empty() && !right.empty());
    std::vector<Node> nodes = left;
    append_binary_arena(nodes, type, right);
    return nodes;
}

// Extracts the subtree rooted at @p root_index from @p nodes into a standalone
// arena (root last, post-order), remapping child indices. Walked on an explicit
// stack, since the subtree can be as deep as the formula is long.
std::vector<Node> extract_subtree(const std::vector<Node>& nodes,
                                  std::size_t root_index) {
    struct Frame {
        std::size_t m_index;
        bool m_children_done;
    };
    std::vector<Node> result;
    std::vector<Frame> stack{Frame{root_index, false}};
    // New indices of finished subtrees, a right child above its left sibling.
    std::vector<std::size_t> done;
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        const Node& node = nodes[frame.m_index];
        const bool has_children =
            is_unary_node(node.m_type) || is_binary_node(node.m_type);
        if (has_children && !frame.m_children_done) {
            stack.push_back(Frame{frame.m_index, true});
            if (is_binary_node(node.m_type)) {
                stack.push_back(Frame{node.m_right, false});
            }
            stack.push_back(Frame{node.m_left, false});
            continue;
        }
        Node copy = node;
        if (is_unary_node(copy.m_type)) {
            copy.m_left = done.back();
            done.pop_back();
        } else if (is_binary_node(copy.m_type)) {
            copy.m_right = done.back();
            done.pop_back();
            copy.m_left = done.back();
            done.pop_back();
        } else {
            copy.m_left = 0;
            copy.m_right = 0;
        }
        result.push_back(std::move(copy));
        done.push_back(result.size() - 1);
    }
    return result;
}

std::size_t append_arena(std::vector<Node>& nodes,
                         const std::vector<Node>& source) {
    assert(!source.empty());
    const std::size_t offset = nodes.size();
    for (Node node : source) {
        if (is_unary_node(node.m_type)) {
            node.m_left += offset;
        } else if (is_binary_node(node.m_type)) {
            node.m_left += offset;
            node.m_right += offset;
        }
        nodes.push_back(std::move(node));
    }
    return offset;
}

}  // namespace prop_formula_internal

Formula Formula::make_atom(const std::string& atom) { return Formula(atom); }

Formula Formula::from_node_arena(
    std::vector<prop_formula_internal::Node> nodes) {
    return Formula(std::make_shared<const Impl>(std::move(nodes)));
}

Formula Formula::make_unary(Kind kind, const Formula& child) {
    // Built on the arena; see the note at the top of this file.
    assert(kind == Kind::Not || kind == Kind::Next ||
           kind == Kind::Eventually || kind == Kind::Globally);
    return Formula::from_node_arena(
        prop_formula_internal::build_unary_arena(kind, child.m_impl->m_nodes));
}

Formula Formula::make_binary(Kind kind, const Formula& left,
                             const Formula& right) {
    switch (kind) {
        case Kind::And:
        case Kind::Or:
        case Kind::Implies:
        case Kind::Iff:
        case Kind::Until:
        case Kind::Release:
        case Kind::WeakUntil:
            return Formula::from_node_arena(
                prop_formula_internal::build_binary_arena(
                    kind, left.m_impl->m_nodes, right.m_impl->m_nodes));
        case Kind::Atom:
        case Kind::Not:
        case Kind::Next:
        case Kind::Eventually:
        case Kind::Globally:
            assert(false);
            __builtin_unreachable();
    }
    __builtin_unreachable();
}

Formula::Builder::Builder() = default;
Formula::Builder::~Builder() = default;
Formula::Builder::Builder(Builder&&) noexcept = default;
Formula::Builder& Formula::Builder::operator=(Builder&&) noexcept = default;

void Formula::Builder::reserve(std::size_t n_nodes) {
    m_nodes.reserve(n_nodes);
}

void Formula::Builder::push(const Formula& formula) {
    m_starts.push_back(
        prop_formula_internal::append_arena(m_nodes, formula.m_impl->m_nodes));
}

void Formula::Builder::unary(Kind kind) {
    assert(prop_formula_internal::is_unary_node(kind));
    assert(!m_starts.empty());
    const std::size_t child_root = m_nodes.size() - 1;
    m_nodes.push_back(prop_formula_internal::Node{kind, "", child_root, 0});
}

void Formula::Builder::binary(Kind kind) {
    assert(prop_formula_internal::is_binary_node(kind));
    assert(m_starts.size() >= 2);
    const std::size_t right_start = m_starts.back();
    m_starts.pop_back();
    const std::size_t left_root = right_start - 1;
    const std::size_t right_root = m_nodes.size() - 1;
    m_nodes.push_back(
        prop_formula_internal::Node{kind, "", left_root, right_root});
}

Formula Formula::Builder::pop() {
    assert(!m_starts.empty());
    const std::size_t start = m_starts.back();
    m_starts.pop_back();
    std::vector<prop_formula_internal::Node> nodes;
    nodes.reserve(m_nodes.size() - start);
    for (std::size_t i = start; i < m_nodes.size(); ++i) {
        prop_formula_internal::Node node = std::move(m_nodes[i]);
        if (prop_formula_internal::is_unary_node(node.m_type)) {
            node.m_left -= start;
        } else if (prop_formula_internal::is_binary_node(node.m_type)) {
            node.m_left -= start;
            node.m_right -= start;
        }
        nodes.push_back(std::move(node));
    }
    m_nodes.resize(start);
    return Formula::from_node_arena(std::move(nodes));
}

std::size_t Formula::Builder::size() const noexcept { return m_starts.size(); }

std::vector<Formula> Formula::chain_operands(Kind kind) const {
    assert(prop_formula_internal::is_binary_node(kind));
    const std::vector<prop_formula_internal::Node>& nodes = m_impl->m_nodes;
    if (nodes.back().m_type != kind) {
        return {*this};
    }
    std::vector<Formula> operands;
    std::vector<std::size_t> stack{nodes.size() - 1};
    while (!stack.empty()) {
        const std::size_t index = stack.back();
        stack.pop_back();
        const prop_formula_internal::Node& node = nodes[index];
        if (node.m_type == kind) {
            stack.push_back(node.m_right);
            stack.push_back(node.m_left);
            continue;
        }
        operands.push_back(from_node_arena(
            prop_formula_internal::extract_subtree(nodes, index)));
    }
    return operands;
}

// A subtree is the run [m_start, m_root] of a post-order arena, so a unary
// node's operand ends just below it, and a binary node's right operand does
// too, with its left operand ending just below that. The asserts check the
// layout every construction path keeps.
Formula::Kind Formula::Subtree::kind() const {
    return (*m_nodes)[m_root].m_type;
}

const std::string* Formula::Subtree::atom_name() const {
    const prop_formula_internal::Node& node = (*m_nodes)[m_root];
    return node.m_type == Kind::Atom ? &node.m_variable : nullptr;
}

Formula::Subtree Formula::Subtree::child() const {
    const prop_formula_internal::Node& node = (*m_nodes)[m_root];
    assert(prop_formula_internal::is_unary_node(node.m_type));
    assert(node.m_left + 1 == m_root);
    return {m_nodes, m_start, node.m_left};
}

Formula::Subtree Formula::Subtree::left() const {
    const prop_formula_internal::Node& node = (*m_nodes)[m_root];
    assert(prop_formula_internal::is_binary_node(node.m_type));
    assert(node.m_right + 1 == m_root && node.m_left < node.m_right);
    return {m_nodes, m_start, node.m_left};
}

Formula::Subtree Formula::Subtree::right() const {
    const prop_formula_internal::Node& node = (*m_nodes)[m_root];
    assert(prop_formula_internal::is_binary_node(node.m_type));
    assert(node.m_right + 1 == m_root && node.m_left < node.m_right);
    return {m_nodes, node.m_left + 1, node.m_right};
}

std::size_t Formula::Subtree::size() const { return m_root - m_start + 1; }

std::size_t Formula::Subtree::index() const { return m_root; }

Formula Formula::Subtree::formula() const {
    std::vector<prop_formula_internal::Node> nodes;
    nodes.reserve(size());
    for (std::size_t index = m_start; index <= m_root; ++index) {
        prop_formula_internal::Node node = (*m_nodes)[index];
        if (prop_formula_internal::is_unary_node(node.m_type)) {
            node.m_left -= m_start;
        } else if (prop_formula_internal::is_binary_node(node.m_type)) {
            node.m_left -= m_start;
            node.m_right -= m_start;
        }
        nodes.push_back(std::move(node));
    }
    return from_node_arena(std::move(nodes));
}

bool Formula::Subtree::equals(const Formula& other) const {
    const std::vector<prop_formula_internal::Node>& theirs =
        other.m_impl->m_nodes;
    if (theirs.size() != size()) {
        return false;
    }
    for (std::size_t offset = 0; offset < theirs.size(); ++offset) {
        const prop_formula_internal::Node& mine = (*m_nodes)[m_start + offset];
        const prop_formula_internal::Node& their = theirs[offset];
        if (mine.m_type != their.m_type ||
            mine.m_variable != their.m_variable) {
            return false;
        }
        // As formula() would rebase them.
        const bool unary = prop_formula_internal::is_unary_node(mine.m_type);
        const bool binary = prop_formula_internal::is_binary_node(mine.m_type);
        const std::size_t left =
            unary || binary ? mine.m_left - m_start : mine.m_left;
        const std::size_t right =
            binary ? mine.m_right - m_start : mine.m_right;
        if (left != their.m_left || right != their.m_right) {
            return false;
        }
    }
    return true;
}

Formula::Subtree Formula::root() const {
    return {&m_impl->m_nodes, 0, m_impl->m_nodes.size() - 1};
}

Formula::Assembler::Assembler() = default;
Formula::Assembler::~Assembler() = default;
Formula::Assembler::Assembler(Assembler&&) noexcept = default;
Formula::Assembler& Formula::Assembler::operator=(Assembler&&) noexcept =
    default;

Formula::Assembler::Id Formula::Assembler::add(const Formula& formula) {
    (void)prop_formula_internal::append_arena(m_nodes, formula.m_impl->m_nodes);
    return m_nodes.size() - 1;
}

Formula::Assembler::Id Formula::Assembler::add(const Subtree& subtree) {
    const std::size_t offset = m_nodes.size();
    for (std::size_t index = subtree.m_start; index <= subtree.m_root;
         ++index) {
        prop_formula_internal::Node node = (*subtree.m_nodes)[index];
        if (prop_formula_internal::is_unary_node(node.m_type)) {
            node.m_left = node.m_left - subtree.m_start + offset;
        } else if (prop_formula_internal::is_binary_node(node.m_type)) {
            node.m_left = node.m_left - subtree.m_start + offset;
            node.m_right = node.m_right - subtree.m_start + offset;
        }
        m_nodes.push_back(std::move(node));
    }
    return m_nodes.size() - 1;
}

Formula::Assembler::Id Formula::Assembler::unary(Kind kind, Id child) {
    assert(prop_formula_internal::is_unary_node(kind));
    assert(child < m_nodes.size());
    m_nodes.push_back(prop_formula_internal::Node{kind, "", child, 0});
    return m_nodes.size() - 1;
}

Formula::Assembler::Id Formula::Assembler::binary(Kind kind, Id left,
                                                  Id right) {
    assert(prop_formula_internal::is_binary_node(kind));
    assert(left < m_nodes.size() && right < m_nodes.size());
    m_nodes.push_back(prop_formula_internal::Node{kind, "", left, right});
    return m_nodes.size() - 1;
}

// extract_subtree lays the nodes reachable from the root out in post-order,
// which is the layout make_unary and make_binary give.
Formula Formula::Assembler::build(Id root) const {
    return from_node_arena(
        prop_formula_internal::extract_subtree(m_nodes, root));
}

Formula::Kind Formula::kind() const {
    assert(!m_impl->m_nodes.empty());
    return m_impl->m_nodes.back().m_type;
}

std::optional<std::string> Formula::atom_name() const {
    const prop_formula_internal::Node& root = m_impl->m_nodes.back();
    if (root.m_type != prop_formula_internal::NodeType::Atom) {
        return std::nullopt;
    }
    return root.m_variable;
}

std::optional<Formula> Formula::unary_child() const {
    // Extracted from the arena; see the note at the top of this file.
    const prop_formula_internal::Node& root = m_impl->m_nodes.back();
    if (!prop_formula_internal::is_unary_node(root.m_type)) {
        return std::nullopt;
    }
    return from_node_arena(
        prop_formula_internal::extract_subtree(m_impl->m_nodes, root.m_left));
}

std::optional<std::pair<Formula, Formula>> Formula::binary_children() const {
    const prop_formula_internal::Node& root = m_impl->m_nodes.back();
    if (!prop_formula_internal::is_binary_node(root.m_type)) {
        return std::nullopt;
    }
    return std::make_pair(
        from_node_arena(prop_formula_internal::extract_subtree(m_impl->m_nodes,
                                                               root.m_left)),
        from_node_arena(prop_formula_internal::extract_subtree(m_impl->m_nodes,
                                                               root.m_right)));
}
