#include <cassert>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "identifier.hpp"
#include "internal.hpp"

namespace {

class Parser {
   private:
    std::string m_text;
    std::size_t m_position = 0;
    std::vector<prop_formula_internal::Node> m_nodes;
    bool m_failed = false;

   public:
    explicit Parser(std::string text) : m_text(std::move(text)) {}

    [[nodiscard]] bool failed() const { return m_failed; }

    // Always returns a non-empty, root-last arena, malformed input included:
    // every production pushes a node, so the walk has something to return
    // whatever it was handed. Whether the string was well formed is `failed()`,
    // and what to do about that belongs to the caller -- parse_formula asserts,
    // try_parse_formula reports. Asserting in here would fire on both.
    std::vector<prop_formula_internal::Node> parse() {
        m_position = 0;
        m_nodes.clear();
        m_failed = false;
        // Only the assert below reads this, so it is unused under NDEBUG.
        [[maybe_unused]] const std::size_t root = parse_iff();
        skip_whitespace();
        if (!at_end() || m_nodes.empty()) {
            m_failed = true;
        }
        // Root-last is an invariant every arena consumer relies on, and it
        // holds by construction: each production returns the index of the most
        // recently pushed node. It used to be "restored" here by erasing the
        // root and re-pushing it, which could only ever have corrupted the
        // arena -- erase shifts every later node down one without remapping the
        // m_left/m_right indices pointing at them. Assert it instead.
        assert(m_nodes.empty() || root == m_nodes.size() - 1);
        return m_nodes;
    }

   private:
    // The grammar, loosest to tightest:
    //
    //   iff      := implies ("<->" implies)*
    //   implies  := or ("->" implies)?            right-associative
    //   or       := and ("|" and)*
    //   and      := temporal ("&" temporal)*
    //   temporal := unary (("U" | "R" | "W") unary)*
    //   unary    := ("!" | "~" | "X" | "F" | "G") unary | "(" iff ")" | name
    //
    // Run on an explicit stack of frames rather than as one function per rule
    // calling the next. Nesting depth is set by the text, and the text is
    // often a tool's output or this file's own rendering, which parenthesises
    // every operand: a guard label 10^5 operators long nests 10^5 deep, which
    // overflowed a worker thread's stack as recursion. Each frame is one rule
    // invocation, stepped exactly as the recursive version ran it, so nodes
    // are pushed in the same order and the arena is the same.
    enum class Rule : std::uint8_t { Iff, Implies, Or, And, Temporal, Unary };

    struct Frame {
        Rule m_rule = Rule::Iff;
        std::uint8_t m_stage = 0;
        prop_formula_internal::NodeType m_operator =
            prop_formula_internal::NodeType::Variable;
        std::size_t m_lhs = 0;
    };

    std::size_t parse_iff() {
        std::vector<Frame> stack{Frame{Rule::Iff}};
        // The value the frame just popped returned, which its caller reads
        // when it resumes.
        std::size_t value = 0;
        while (!stack.empty()) {
            const std::optional<Rule> callee = step(stack.back(), value);
            if (callee) {
                stack.push_back(Frame{*callee});
            } else {
                stack.pop_back();
            }
        }
        return value;
    }

    // Advances @p frame until it calls a rule or returns. Returns the rule to
    // call, having recorded in the frame where to resume; or std::nullopt
    // with the frame's result in @p value. On resumption @p value holds what
    // the callee returned.
    std::optional<Rule> step(Frame& frame, std::size_t& value) {
        using prop_formula_internal::NodeType;
        switch (frame.m_rule) {
            case Rule::Iff:
                return step_left_chain(frame, value, "<->", NodeType::Iff,
                                       Rule::Implies);
            case Rule::Implies:
                if (frame.m_stage == 0) {
                    frame.m_stage = 1;
                    return Rule::Or;
                }
                if (frame.m_stage == 1) {
                    frame.m_lhs = value;
                    if (try_consume("->")) {
                        frame.m_stage = 2;
                        return Rule::Implies;
                    }
                    return std::nullopt;
                }
                value = push_binary(NodeType::Implies, frame.m_lhs, value);
                return std::nullopt;
            case Rule::Or:
                return step_left_chain(frame, value, "|", NodeType::Or,
                                       Rule::And);
            case Rule::And:
                return step_left_chain(frame, value, "&", NodeType::And,
                                       Rule::Temporal);
            case Rule::Temporal:
                if (frame.m_stage == 0) {
                    frame.m_stage = 1;
                    return Rule::Unary;
                }
                if (frame.m_stage == 1) {
                    frame.m_lhs = value;
                } else {
                    frame.m_lhs =
                        push_binary(frame.m_operator, frame.m_lhs, value);
                }
                if (const std::optional<NodeType> type =
                        try_consume_temporal_binary()) {
                    frame.m_operator = *type;
                    frame.m_stage = 2;
                    return Rule::Unary;
                }
                value = frame.m_lhs;
                return std::nullopt;
            case Rule::Unary:
                return step_unary(frame, value);
        }
        __builtin_unreachable();
    }

    // A left-associative chain: operand (token operand)*.
    std::optional<Rule> step_left_chain(Frame& frame, std::size_t& value,
                                        const std::string& token,
                                        prop_formula_internal::NodeType type,
                                        Rule operand) {
        if (frame.m_stage == 0) {
            frame.m_stage = 1;
            return operand;
        }
        if (frame.m_stage == 1) {
            frame.m_lhs = value;
        } else {
            frame.m_lhs = push_binary(type, frame.m_lhs, value);
        }
        if (try_consume(token)) {
            frame.m_stage = 2;
            return operand;
        }
        value = frame.m_lhs;
        return std::nullopt;
    }

    std::optional<Rule> step_unary(Frame& frame, std::size_t& value) {
        using prop_formula_internal::NodeType;
        if (frame.m_stage == 1) {
            value = push_unary(frame.m_operator, value);
            return std::nullopt;
        }
        if (frame.m_stage == 2) {
            if (!try_consume(")")) {
                m_failed = true;
            }
            return std::nullopt;
        }
        std::optional<NodeType> type;
        if (try_consume("!") || try_consume("~")) {
            type = NodeType::Not;
        } else if (try_consume_keyword("X")) {
            type = NodeType::Next;
        } else if (try_consume_keyword("F")) {
            type = NodeType::Eventually;
        } else if (try_consume_keyword("G")) {
            type = NodeType::Globally;
        }
        if (type) {
            frame.m_operator = *type;
            frame.m_stage = 1;
            return Rule::Unary;
        }
        if (try_consume("(")) {
            frame.m_stage = 2;
            return Rule::Iff;
        }
        value = parse_variable();
        return std::nullopt;
    }

    std::optional<prop_formula_internal::NodeType>
    try_consume_temporal_binary() {
        if (try_consume_keyword("U")) {
            return prop_formula_internal::NodeType::Until;
        }
        if (try_consume_keyword("R")) {
            return prop_formula_internal::NodeType::Release;
        }
        if (try_consume_keyword("W")) {
            return prop_formula_internal::NodeType::WeakUntil;
        }
        return std::nullopt;
    }

    std::size_t parse_variable() {
        skip_whitespace();
        // An empty name rather than a read past the end: every production
        // above returns an index, so the walk has to produce a node even on a
        // string it cannot read.
        if (at_end()) {
            m_failed = true;
            m_nodes.push_back(prop_formula_internal::Node{
                prop_formula_internal::NodeType::Variable, "", 0, 0});
            return m_nodes.size() - 1;
        }
        const char first = m_text[m_position];
        if (!is_identifier_start(first)) {
            m_failed = true;
        }
        std::string name;
        name.push_back(first);
        ++m_position;
        while (!at_end()) {
            const char character = m_text[m_position];
            if (is_identifier_char(character)) {
                name.push_back(character);
                ++m_position;
                continue;
            }
            break;
        }

        m_nodes.push_back(prop_formula_internal::Node{
            prop_formula_internal::NodeType::Variable, name, 0, 0});
        return m_nodes.size() - 1;
    }

    std::size_t push_unary(prop_formula_internal::NodeType type,
                           std::size_t child) {
        m_nodes.push_back(prop_formula_internal::Node{type, "", child, 0});
        return m_nodes.size() - 1;
    }

    std::size_t push_binary(prop_formula_internal::NodeType type,
                            std::size_t lhs, std::size_t rhs) {
        m_nodes.push_back(prop_formula_internal::Node{type, "", lhs, rhs});
        return m_nodes.size() - 1;
    }

    // An operator spelled as a letter is only an operator when the next
    // character cannot continue an identifier, so `Grant` lexes as one atom
    // and `G(rant)` as the operator. Atoms carry an `iap_` prefix on the
    // search path, but the TLSF corpus and the tests use bare names.
    bool try_consume_keyword(const std::string& token) {
        skip_whitespace();
        if (m_position > m_text.size() ||
            m_text.compare(m_position, token.size(), token) != 0) {
            return false;
        }
        const std::size_t after = m_position + token.size();
        if (after < m_text.size()) {
            const char next = m_text[after];
            if (is_identifier_char(next)) {
                return false;
            }
        }
        m_position = after;
        return true;
    }

    bool try_consume(const std::string& token) {
        skip_whitespace();
        if (m_position > m_text.size()) {
            return false;
        }
        if (m_text.compare(m_position, token.size(), token) == 0) {
            m_position += token.size();
            return true;
        }
        return false;
    }

    void skip_whitespace() {
        while (!at_end() && (std::isspace(static_cast<unsigned char>(
                                 m_text[m_position])) != 0)) {
            ++m_position;
        }
    }

    [[nodiscard]] bool at_end() const { return m_position >= m_text.size(); }
};

}  // namespace

namespace prop_formula_internal {

std::vector<Node> parse_formula(const std::string& formula) {
    Parser parser(formula);
    std::vector<Node> nodes = parser.parse();
    // The asserting entry point, unchanged in what it promises: a caller here
    // built its own input, so a string this cannot read is a defect. Under
    // NDEBUG it returns the partial arena, as it always has.
    assert(!parser.failed());
    return nodes;
}

std::optional<std::vector<Node>> try_parse_formula(const std::string& formula) {
    Parser parser(formula);
    std::vector<Node> nodes = parser.parse();
    if (parser.failed()) {
        return std::nullopt;
    }
    return nodes;
}

}  // namespace prop_formula_internal

Formula::Impl::Impl(const std::string& formula)
    : m_nodes(prop_formula_internal::parse_formula(formula)) {}

std::optional<Formula> Formula::try_parse(const std::string& formula) {
    auto nodes = prop_formula_internal::try_parse_formula(formula);
    if (!nodes) {
        return std::nullopt;
    }
    Formula parsed;
    parsed.m_impl = std::make_shared<Impl>(std::move(*nodes));
    return parsed;
}
