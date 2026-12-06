#include <cassert>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "internal.hpp"

// Both passes rebuild the formula bottom-up on one arena, each finished
// operand a contiguous run with its root last, and fold a node by rewriting
// the run in place: keeping an operand moves it down over the rest, so a fold
// costs the operand it keeps, never the whole subtree. The folds used to work
// on Formula values through rewrite_post_order, which copied every subtree
// out at every level and cost O(n * d) on a formula n nodes and d deep.
//
// The result is the arena that pass built: the same folds in the same order,
// and every node laid out as make_unary and make_binary lay it out.

namespace {

using prop_formula_internal::is_binary_node;
using prop_formula_internal::is_unary_node;
using prop_formula_internal::Node;
using prop_formula_internal::NodeType;

// One finished operand: the run [m_start, m_root].
struct Run {
    std::size_t m_start;
    std::size_t m_root;

    [[nodiscard]] std::size_t size() const { return m_root - m_start + 1; }
};

class Work {
   public:
    explicit Work(std::size_t capacity) { m_nodes.reserve(capacity); }

    // Appends @p node, whose children are the finished operands on top.
    void append(const Node& node) {
        if (node.m_type == NodeType::Atom) {
            m_starts.push_back(m_nodes.size());
            m_nodes.push_back(Node{NodeType::Atom, node.m_variable, 0, 0});
        } else if (is_unary_node(node.m_type)) {
            m_nodes.push_back(Node{node.m_type, "", m_nodes.size() - 1, 0});
        } else {
            const std::size_t right_start = m_starts.back();
            m_starts.pop_back();
            m_nodes.push_back(
                Node{node.m_type, "", right_start - 1, m_nodes.size() - 1});
        }
    }

    [[nodiscard]] Run top() const {
        return Run{m_starts.back(), m_nodes.size() - 1};
    }

    [[nodiscard]] NodeType kind(Run run) const {
        return m_nodes[run.m_root].m_type;
    }

    [[nodiscard]] static Run child(Run run) {
        return Run{run.m_start, run.m_root - 1};
    }

    [[nodiscard]] Run left(Run run) const {
        return Run{run.m_start, m_nodes[run.m_root].m_left};
    }

    [[nodiscard]] Run right(Run run) const {
        return Run{m_nodes[run.m_root].m_left + 1, run.m_root - 1};
    }

    [[nodiscard]] bool is_constant(Run run, const char* name) const {
        const Node& node = m_nodes[run.m_root];
        return node.m_type == NodeType::Atom && node.m_variable == name;
    }

    [[nodiscard]] bool is_true(Run run) const {
        return is_constant(run, "true");
    }

    [[nodiscard]] bool is_false(Run run) const {
        return is_constant(run, "false");
    }

    // Whether the two runs hold equal formulae: equal arenas once each is
    // rebased to start at 0.
    [[nodiscard]] bool equal(Run lhs, Run rhs) const {
        if (lhs.size() != rhs.size()) {
            return false;
        }
        for (std::size_t offset = 0; offset < lhs.size(); ++offset) {
            const Node& one = m_nodes[lhs.m_start + offset];
            const Node& other = m_nodes[rhs.m_start + offset];
            if (one.m_type != other.m_type ||
                one.m_variable != other.m_variable) {
                return false;
            }
            if (is_unary_node(one.m_type) &&
                one.m_left - lhs.m_start != other.m_left - rhs.m_start) {
                return false;
            }
            if (is_binary_node(one.m_type) &&
                (one.m_left - lhs.m_start != other.m_left - rhs.m_start ||
                 one.m_right - lhs.m_start != other.m_right - rhs.m_start)) {
                return false;
            }
        }
        return true;
    }

    // True when one of @p lhs / @p rhs is the syntactic negation of the
    // other, i.e. they form a complementary pair phi / !phi.
    [[nodiscard]] bool is_negation_of(Run lhs, Run rhs) const {
        return (kind(lhs) == NodeType::Not && equal(child(lhs), rhs)) ||
               (kind(rhs) == NodeType::Not && equal(child(rhs), lhs));
    }

    // Replaces the top operand with @p kept, a run inside it.
    void keep(Run kept) {
        const std::size_t start = m_starts.back();
        const std::size_t shift = kept.m_start - start;
        if (shift != 0) {
            for (std::size_t index = kept.m_start; index <= kept.m_root;
                 ++index) {
                Node node = std::move(m_nodes[index]);
                if (is_unary_node(node.m_type)) {
                    node.m_left -= shift;
                } else if (is_binary_node(node.m_type)) {
                    node.m_left -= shift;
                    node.m_right -= shift;
                }
                m_nodes[index - shift] = std::move(node);
            }
        }
        m_nodes.resize(start + kept.size());
    }

    // Replaces the top operand with the constant @p name.
    void become_constant(const char* name) {
        m_nodes.resize(m_starts.back());
        m_nodes.push_back(Node{NodeType::Atom, name, 0, 0});
    }

    // Replaces the top operand with op(@p operand), a run inside it.
    void become_unary(NodeType type, Run operand) {
        keep(operand);
        m_nodes.push_back(Node{type, "", m_nodes.size() - 1, 0});
    }

    // Replaces the top operand with the negation of @p operand, a run inside
    // it, collapsing !!A -> A and folding the boolean constants, so that
    // simplification never introduces a fresh double negation that a single
    // post-order pass would leave behind.
    void become_negation(Run operand) {
        if (kind(operand) == NodeType::Not) {
            keep(child(operand));
        } else if (is_true(operand)) {
            become_constant("false");
        } else if (is_false(operand)) {
            become_constant("true");
        } else {
            become_unary(NodeType::Not, operand);
        }
    }

    [[nodiscard]] std::vector<Node> release() && {
        assert(m_starts.size() == 1 && m_starts.back() == 0);
        return std::move(m_nodes);
    }

   private:
    std::vector<Node> m_nodes;
    // Index in m_nodes where each finished operand starts.
    std::vector<std::size_t> m_starts;
};

void simplify_not(Work& work, Run node) {
    const Run child = Work::child(node);
    if (work.kind(child) == NodeType::Not) {
        work.keep(Work::child(child));
        return;
    }
    if (work.is_true(child)) {
        work.become_constant("false");
        return;
    }
    if (work.is_false(child)) {
        work.become_constant("true");
    }
}

void simplify_and(Work& work, Run lhs, Run rhs) {
    if (work.equal(lhs, rhs)) {
        work.keep(lhs);
        return;
    }
    if (work.is_true(lhs)) {
        work.keep(rhs);
        return;
    }
    if (work.is_true(rhs)) {
        work.keep(lhs);
        return;
    }
    if (work.is_false(lhs) || work.is_false(rhs) ||
        work.is_negation_of(lhs, rhs)) {
        // Annihilation with false and contradiction A & !A both collapse to
        // false.
        work.become_constant("false");
    }
}

void simplify_or(Work& work, Run lhs, Run rhs) {
    if (work.equal(lhs, rhs)) {
        work.keep(lhs);
        return;
    }
    if (work.is_true(lhs) || work.is_true(rhs) ||
        work.is_negation_of(lhs, rhs)) {
        // Excluded middle A | !A collapses to true.
        work.become_constant("true");
        return;
    }
    if (work.is_false(rhs)) {
        // Identity with false: A | false -> A, false | A -> A.
        work.keep(lhs);
        return;
    }
    if (work.is_false(lhs)) {
        work.keep(rhs);
    }
}

void simplify_implies(Work& work, Run lhs, Run rhs) {
    // false -> A is vacuously true; A -> false is !A.
    if (work.equal(lhs, rhs) || work.is_true(rhs)) {
        work.become_constant("true");
        return;
    }
    if (work.is_true(lhs)) {
        work.keep(rhs);
        return;
    }
    if (work.is_false(lhs)) {
        work.become_constant("true");
        return;
    }
    if (work.is_false(rhs)) {
        work.become_negation(lhs);
    }
}

void simplify_iff(Work& work, Run lhs, Run rhs) {
    // A <-> false is !A; complementary operands A <-> !A are contradictory.
    if (work.equal(lhs, rhs)) {
        work.become_constant("true");
        return;
    }
    if (work.is_true(lhs)) {
        work.keep(rhs);
        return;
    }
    if (work.is_true(rhs)) {
        work.keep(lhs);
        return;
    }
    if (work.is_false(lhs)) {
        work.become_negation(rhs);
        return;
    }
    if (work.is_false(rhs)) {
        work.become_negation(lhs);
        return;
    }
    if (work.is_negation_of(lhs, rhs)) {
        work.become_constant("false");
    }
}

// The boolean constants fold through every temporal operator, and nothing here
// did that: simplify() folded them propositionally only, so the `Constant`
// monotone rewrite's own output left `G(false)`, `X(true)` and
// `(true) W (false)` standing as distinct spellings of one constant. Measured
// over 14 specifications, 30.4% of the formulae reaching ltlfilt and
// 43.7% of those reaching ltlsynt mention a constant, and each distinct
// spelling buys its own exec of both. This is not a wall-time change -- a
// paired A/B over 33 cases read null, the fold moving the search on the TLSF
// path faster than it saves anything -- so the case for it is that a guarantee
// which folds to `true` is a gutted guarantee whether or not anything notices.
//
// X, F and G all preserve both constants: a constant holds at every timepoint
// or at none.
//
// G G φ ≡ G φ and F F φ ≡ F φ. Nothing else folded these, so every one the
// operators built survived into the written repair: the 2026-08-14-aurus-h2h
// corpus carries 102 `G(G(` nestings and 99 `F(F(` against zero in any of the
// 25 inputs. They cost size in every n_subformulae-based score, budget against
// the bloat cap, and states in the automata ltl2tgba and Ganak build. X has no
// idempotence to exploit -- X X φ is a genuinely different formula from X φ --
// but it does fold a constant operand.
void simplify_temporal_unary(Work& work, Run node) {
    const Run child = Work::child(node);
    if (work.is_true(child) || work.is_false(child)) {
        work.keep(child);
        return;
    }
    if (work.kind(node) != NodeType::Next &&
        work.kind(child) == work.kind(node)) {
        work.keep(child);
    }
}

// phi U psi, phi W psi and phi R psi with a constant operand. Each identity is
// read off the fixpoint expansion; W and R are the two that do not simply
// annihilate, since phi W false == G phi and false R psi == G psi.
//
// Failing those, φ U φ, φ W φ and φ R φ are all equivalent to φ: each says φ
// holds now, or holds until itself, which is the same demand. The
// propositional folder already collapsed the ∧ and ∨ forms of a self-join,
// which is why the corpus holds 33 W and 23 U self-joins and no ∧ or ∨ ones.
void simplify_temporal_binary(Work& work, Run node, Run lhs, Run rhs) {
    const bool lhs_true = work.is_true(lhs);
    const bool lhs_false = work.is_false(lhs);
    const bool rhs_true = work.is_true(rhs);
    const bool rhs_false = work.is_false(rhs);
    switch (work.kind(node)) {
        case NodeType::Until:
            // phi U true == true; phi U false == false; false U psi == psi;
            // true U psi == F psi.
            if (rhs_true || rhs_false || lhs_false) {
                work.keep(rhs);
                return;
            }
            if (lhs_true) {
                work.become_unary(NodeType::Eventually, rhs);
                return;
            }
            break;
        case NodeType::WeakUntil:
            // phi W true == true; true W psi == true; false W psi == psi;
            // phi W false == G phi.
            if (rhs_true || lhs_false) {
                work.keep(rhs);
                return;
            }
            if (lhs_true) {
                work.keep(lhs);
                return;
            }
            if (rhs_false) {
                work.become_unary(NodeType::Globally, lhs);
                return;
            }
            break;
        case NodeType::Release:
            // phi R true == true; phi R false == false; true R psi == psi;
            // false R psi == G psi.
            if (rhs_true || rhs_false || lhs_true) {
                work.keep(rhs);
                return;
            }
            if (lhs_false) {
                work.become_unary(NodeType::Globally, rhs);
                return;
            }
            break;
        default:
            assert(false);
            __builtin_unreachable();
    }
    if (work.equal(lhs, rhs)) {
        work.keep(lhs);
    }
}

void simplify_node(Work& work) {
    const Run node = work.top();
    switch (work.kind(node)) {
        case NodeType::Atom:
            return;
        case NodeType::Not:
            simplify_not(work, node);
            return;
        case NodeType::Next:
        case NodeType::Eventually:
        case NodeType::Globally:
            simplify_temporal_unary(work, node);
            return;
        case NodeType::And:
            simplify_and(work, work.left(node), work.right(node));
            return;
        case NodeType::Or:
            simplify_or(work, work.left(node), work.right(node));
            return;
        case NodeType::Implies:
            simplify_implies(work, work.left(node), work.right(node));
            return;
        case NodeType::Iff:
            simplify_iff(work, work.left(node), work.right(node));
            return;
        case NodeType::Until:
        case NodeType::Release:
        case NodeType::WeakUntil:
            simplify_temporal_binary(work, node, work.left(node),
                                     work.right(node));
            return;
    }
}

void strip_double_negation(Work& work) {
    const Run node = work.top();
    if (work.kind(node) != NodeType::Not) {
        return;
    }
    const Run child = Work::child(node);
    if (work.kind(child) == NodeType::Not) {
        work.keep(Work::child(child));
    }
}

template <typename Fold>
std::vector<Node> fold_post_order(const std::vector<Node>& nodes, Fold fold) {
    Work work(nodes.size());
    prop_formula_internal::walk_post_order(nodes, [&](const Node& node) {
        work.append(node);
        fold(work);
    });
    return std::move(work).release();
}

}  // namespace

void Formula::remove_double_negation() {
    *this = from_node_arena(
        fold_post_order(m_impl->m_nodes, strip_double_negation));
}

void Formula::simplify() {
    *this = from_node_arena(fold_post_order(m_impl->m_nodes, simplify_node));
}
