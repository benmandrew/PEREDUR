#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "internal.hpp"

namespace {

class TseitinEncoder {
   private:
    const std::vector<prop_formula_internal::Node>& m_nodes;
    int m_next_variable_id = 1;
    std::unordered_map<std::string, int> m_symbol_to_variable;
    std::unordered_map<std::size_t, int> m_node_literal_cache;
    std::vector<std::vector<int>> m_clauses;

   public:
    explicit TseitinEncoder(
        const std::vector<prop_formula_internal::Node>& nodes)
        : m_nodes(nodes) {}

    prop_formula_internal::DimacsCnf encode() {
        assert(!m_nodes.empty());
        const int root_literal =
            encode_node(static_cast<std::size_t>(m_nodes.size() - 1));
        m_clauses.push_back({root_literal});
        return prop_formula_internal::DimacsCnf{m_next_variable_id - 1,
                                                m_clauses};
    }

   private:
    // Every operator emits the full bi-implication, not the single direction
    // plain SAT would need: the output feeds Ganak, and only a definitional
    // encoding leaves each auxiliary variable functionally determined, so that
    // the CNF has the same model count as the original formula.
    //
    // A post-order walk on an explicit stack, left child then right then the
    // node, so variables are numbered and clauses emitted in the order the
    // recursive encoder used. The formula can be a model-counted guard label
    // 10^5 operators deep, too deep to recurse on.
    int encode_node(std::size_t root) {
        struct Frame {
            std::size_t m_index;
            // Children pushed so far.
            std::uint8_t m_pushed;
        };
        std::vector<Frame> stack{Frame{root, 0}};
        // Literals of finished subtrees, a right child above its left sibling.
        std::vector<int> literals;
        while (!stack.empty()) {
            Frame& frame = stack.back();
            const prop_formula_internal::Node& node = m_nodes[frame.m_index];
            if (frame.m_pushed == 0) {
                const auto cache_it = m_node_literal_cache.find(frame.m_index);
                if (cache_it != m_node_literal_cache.end()) {
                    literals.push_back(cache_it->second);
                    stack.pop_back();
                    continue;
                }
                if (node.m_type == prop_formula_internal::NodeType::Variable) {
                    const int literal = get_or_create_symbol(node.m_variable);
                    m_node_literal_cache[frame.m_index] = literal;
                    literals.push_back(literal);
                    stack.pop_back();
                    continue;
                }
            }
            const bool binary =
                prop_formula_internal::is_binary_node(node.m_type);
            if (frame.m_pushed == 0 || (binary && frame.m_pushed == 1)) {
                const std::size_t child =
                    frame.m_pushed == 0 ? node.m_left : node.m_right;
                ++frame.m_pushed;
                // Invalidates frame.
                stack.push_back(Frame{child, 0});
                continue;
            }
            int right = 0;
            if (binary) {
                right = literals.back();
                literals.pop_back();
            }
            const int left = literals.back();
            literals.pop_back();
            const int literal = encode_operator(node.m_type, left, right);
            m_node_literal_cache[frame.m_index] = literal;
            literals.push_back(literal);
            stack.pop_back();
        }
        assert(literals.size() == 1);
        return literals.back();
    }

    // Defines a fresh auxiliary for one operator over its operands' literals;
    // @p right is unused for Not.
    int encode_operator(prop_formula_internal::NodeType type, int left,
                        int right) {
        const int literal = new_auxiliary();
        switch (type) {
            case prop_formula_internal::NodeType::Not:
                add_clause({-literal, -left});
                add_clause({literal, left});
                break;
            case prop_formula_internal::NodeType::And:
                add_clause({-literal, left});
                add_clause({-literal, right});
                add_clause({literal, -left, -right});
                break;
            case prop_formula_internal::NodeType::Or:
                add_clause({literal, -left});
                add_clause({literal, -right});
                add_clause({-literal, left, right});
                break;
            case prop_formula_internal::NodeType::Implies:
                add_clause({-literal, -left, right});
                add_clause({left, literal});
                add_clause({-right, literal});
                break;
            case prop_formula_internal::NodeType::Iff:
                add_clause({-literal, -left, right});
                add_clause({-literal, left, -right});
                add_clause({literal, left, right});
                add_clause({literal, -left, -right});
                break;
            case prop_formula_internal::NodeType::Variable:
            case prop_formula_internal::NodeType::Next:
            case prop_formula_internal::NodeType::Eventually:
            case prop_formula_internal::NodeType::Globally:
            case prop_formula_internal::NodeType::Until:
            case prop_formula_internal::NodeType::Release:
            case prop_formula_internal::NodeType::WeakUntil:
                // Tseitin CNF is defined only for propositional formulae.
                // Temporal operators must never reach here; callers guard with
                // Formula::is_propositional().
                assert(false);
                __builtin_unreachable();
        }
        return literal;
    }

    int get_or_create_symbol(const std::string& name) {
        auto found = m_symbol_to_variable.find(name);
        if (found != m_symbol_to_variable.end()) {
            return found->second;
        }

        const int variable = m_next_variable_id;
        m_symbol_to_variable[name] = variable;
        ++m_next_variable_id;
        return variable;
    }

    int new_auxiliary() {
        const int variable = m_next_variable_id;
        ++m_next_variable_id;
        return variable;
    }

    void add_clause(std::vector<int> clause) {
        m_clauses.push_back(std::move(clause));
    }
};

}  // namespace

namespace prop_formula_internal {

DimacsCnf encode_dimacs(const std::vector<Node>& nodes) {
    TseitinEncoder encoder(nodes);
    return encoder.encode();
}

}  // namespace prop_formula_internal
