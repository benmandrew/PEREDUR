#include "tlsf/parser.hpp"

#include <cassert>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "lexer.hpp"
#include "prop_formula.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

using internal::Tok;
using internal::Token;

[[noreturn]] void reject_construct(const std::string& construct) {
    throw std::invalid_argument(
        "TLSF full-format construct not supported: " + construct +
        ". Lower to basic format first with: syfco -f basic <file>");
}

std::string to_lower(const std::string& value) {
    std::string result = value;
    for (char& character : result) {
        character = static_cast<char>(
            std::tolower(static_cast<unsigned char>(character)));
    }
    return result;
}

// The SEMANTICS value is an unordered, case-insensitive list; unrecognised
// entries are ignored, and a later machine or strictness word overrides an
// earlier one.
Semantics semantics_from_idents(const std::vector<std::string>& idents) {
    bool machine_moore = false;
    bool machine_found = false;
    bool strict = false;
    for (const std::string& ident : idents) {
        const std::string lower = to_lower(ident);
        if (lower == "finite") {
            throw std::invalid_argument(
                "TLSF semantics not supported: finite (LTLf) semantics are "
                "out of scope");
        }
        if (lower == "mealy") {
            machine_moore = false;
            machine_found = true;
        } else if (lower == "moore") {
            machine_moore = true;
            machine_found = true;
        } else if (lower == "strict") {
            strict = true;
        } else if (lower == "standard") {
            strict = false;
        }
    }
    if (!machine_found) {
        throw std::invalid_argument(
            "TLSF parse error: SEMANTICS must name Mealy or Moore");
    }
    if (machine_moore) {
        return strict ? Semantics::MooreStrict : Semantics::MooreStandard;
    }
    return strict ? Semantics::MealyStrict : Semantics::MealyStandard;
}

bool is_ltl_operator_ident(const std::string& text) {
    return text == "X" || text == "F" || text == "G" || text == "U" ||
           text == "R" || text == "W";
}

class Parser {
   public:
    explicit Parser(std::vector<Token> tokens) : m_tokens(std::move(tokens)) {}

    Specification parse() {
        Specification spec;
        parse_info(spec);
        if (peek().m_type == Tok::Ident && peek().m_text == "GLOBAL") {
            reject_construct("GLOBAL block");
        }
        parse_main(spec);
        return spec;
    }

   private:
    std::vector<Token> m_tokens;
    std::size_t m_pos = 0;

    [[nodiscard]] const Token& peek(std::size_t offset = 0) const {
        const std::size_t idx = m_pos + offset;
        return idx < m_tokens.size() ? m_tokens[idx] : m_tokens.back();
    }

    // Clamps on the trailing End token rather than running off the end, which
    // is what makes peek() total and terminates every `while (!at_boundary())
    // advance();` loop.
    const Token& advance() {
        const Token& token = peek();
        if (m_pos + 1 < m_tokens.size()) {
            ++m_pos;
        }
        return token;
    }

    bool accept(Tok type) {
        if (peek().m_type == type) {
            advance();
            return true;
        }
        return false;
    }

    const Token& expect(Tok type, const std::string& what) {
        if (peek().m_type != type) {
            throw std::invalid_argument("TLSF parse error: expected " + what +
                                        " but found '" + peek().m_text + "'");
        }
        return advance();
    }

    const Token& expect_ident(const std::string& value) {
        if (peek().m_type != Tok::Ident || peek().m_text != value) {
            throw std::invalid_argument("TLSF parse error: expected '" + value +
                                        "' but found '" + peek().m_text + "'");
        }
        return advance();
    }

    // Stops a `{ ... }` body loop at the closing brace, or at end of input so
    // a truncated document falls through to the expect() that reports it
    // rather than spinning on the clamped End token.
    [[nodiscard]] bool at_block_end() const {
        return peek().m_type == Tok::RBrace || peek().m_type == Tok::End;
    }

    // --- INFO ---

    // True at the end of the INFO block or the start of the next `KEY:` entry —
    // the boundaries that terminate a semicolon-less INFO value.
    [[nodiscard]] bool at_info_boundary() const {
        if (at_block_end() || peek().m_type == Tok::Semicolon) {
            return true;
        }
        return peek().m_type == Tok::Ident && peek(1).m_type == Tok::Colon;
    }

    void parse_info(Specification& spec) {
        expect_ident("INFO");
        expect(Tok::LBrace, "'{'");
        while (!at_block_end()) {
            parse_info_entry(spec);
        }
        expect(Tok::RBrace, "'}'");
    }

    // TLSF INFO entries are whitespace-separated `KEY: value`, with no `;`
    // terminator (unlike MAIN statements); a stray trailing `;` is tolerated.
    void parse_info_entry(Specification& spec) {
        const Token key = expect(Tok::Ident, "an INFO key");
        expect(Tok::Colon, "':'");
        if (key.m_text == "TITLE") {
            spec.m_title = expect(Tok::String, "a string").m_text;
        } else if (key.m_text == "DESCRIPTION") {
            spec.m_description = expect(Tok::String, "a string").m_text;
        } else if (key.m_text == "SEMANTICS") {
            parse_semantics(spec);  // consumes its own optional ';'
            return;
        } else if (key.m_text == "TARGET") {
            parse_target(spec);  // consumes its own optional ';'
            return;
        } else {
            // TAGS, VERSION, and any other key: the value is discarded, not
            // recorded.
            skip_info_value();  // consumes its own optional ';'
            return;
        }
        accept(Tok::Semicolon);
    }

    void parse_semantics(Specification& spec) {
        std::vector<std::string> idents;
        while (!at_info_boundary()) {
            if (peek().m_type == Tok::Ident) {
                idents.push_back(peek().m_text);
            }
            advance();
        }
        accept(Tok::Semicolon);
        spec.m_semantics = semantics_from_idents(idents);
    }

    // Recorded verbatim for the writer only; see Specification::m_target.
    void parse_target(Specification& spec) {
        std::string target;
        while (!at_info_boundary()) {
            if (peek().m_type == Tok::Ident) {
                target += (target.empty() ? "" : ",") + peek().m_text;
            }
            advance();
        }
        accept(Tok::Semicolon);
        spec.m_target = target;
    }

    void skip_info_value() {
        while (!at_info_boundary()) {
            advance();
        }
        accept(Tok::Semicolon);
    }

    // --- MAIN ---

    void parse_main(Specification& spec) {
        expect_ident("MAIN");
        expect(Tok::LBrace, "'{'");
        while (!at_block_end()) {
            parse_main_section(spec);
        }
        expect(Tok::RBrace, "'}'");
    }

    void parse_main_section(Specification& spec) {
        const Token name = expect(Tok::Ident, "a section name");
        if (name.m_text == "INPUTS") {
            parse_signal_list(spec.m_inputs);
            return;
        }
        if (name.m_text == "OUTPUTS") {
            parse_signal_list(spec.m_outputs);
            return;
        }
        if (name.m_text == "PARAMETERS") {
            reject_construct("PARAMETERS section");
        }
        if (name.m_text == "DEFINITIONS") {
            reject_construct("DEFINITIONS section");
        }
        tlsf::Section* target = section_target(spec, name.m_text);
        if (target == nullptr) {
            throw std::invalid_argument(
                "TLSF parse error: unknown MAIN section '" + name.m_text + "'");
        }
        parse_formula_section(*target);
    }

    static tlsf::Section* section_target(Specification& spec,
                                         const std::string& name) {
        if (name == "INITIALLY") {
            return &spec.m_initially;
        }
        if (name == "PRESET") {
            return &spec.m_preset;
        }
        if (name == "REQUIRE" || name == "REQUIREMENTS") {
            return &spec.m_require;
        }
        if (name == "ASSUME" || name == "ASSUMPTIONS") {
            return &spec.m_assume;
        }
        if (name == "ASSERT" || name == "INVARIANTS") {
            return &spec.m_assert;
        }
        if (name == "GUARANTEE" || name == "GUARANTEES") {
            return &spec.m_guarantee;
        }
        return nullptr;
    }

    void parse_signal_list(std::vector<std::string>& out) {
        expect(Tok::LBrace, "'{'");
        while (!at_block_end()) {
            const Token signal = expect(Tok::Ident, "a signal name");
            if (peek().m_type == Tok::LBracket) {
                reject_construct("bus declaration");
            }
            if (peek().m_type == Tok::LBrace) {
                reject_construct("enumeration");
            }
            out.push_back(signal.m_text);
            expect(Tok::Semicolon, "';'");
        }
        expect(Tok::RBrace, "'}'");
    }

    void parse_formula_section(tlsf::Section& out) {
        expect(Tok::LBrace, "'{'");
        while (!at_block_end()) {
            out.emplace_back(parse_expr());
            expect(Tok::Semicolon, "';'");
        }
        expect(Tok::RBrace, "'}'");
    }

    // --- LTL expression grammar (loosest to tightest) ---
    //
    //   iff     := implies ("<->" implies)*
    //   implies := or ("->" implies)?                    right-associative
    //   or      := and (("|" | "||") and)*
    //   and     := until (("&" | "&&") until)*
    //   until   := unary (("U" | "R" | "W") until)?      right-associative
    //   unary   := "!" unary | "X" ("[" n "]")? unary
    //            | ("F" | "G") ("[" a (".." b)? "]")? unary
    //            | "(" iff ")" | name
    //
    // TLSF's boolean connectives are the doubled `&&`/`||`; the single
    // `&`/`|` are accepted too so SPOT-syntax formulae (e.g.
    // Formula::to_string output) round-trip.
    //
    // Run on an explicit stack of frames rather than as one function per rule
    // calling the next, as in src/prop_formula/parser.cpp. The text sets the
    // nesting depth, and a few thousand `(` or `!` overflowed the stack as
    // recursion. Each frame is one rule invocation, stepped as the recursive
    // version ran it, so tokens are read and checked in the same order.
    enum class Rule : std::uint8_t { Iff, Implies, Or, And, Until, Unary };

    // Where a Unary frame resumes once its operand is parsed.
    enum class After : std::uint8_t { Start, Unary, NextN, Bounded, Paren };

    struct Frame {
        Rule m_rule = Rule::Iff;
        // 0 before the first operand, 1 after it, 2 after a later operand;
        // Unary frames use m_after instead.
        std::uint8_t m_stage = 0;
        After m_after = After::Start;
        Formula::Kind m_kind = Formula::Kind::Atom;
        std::size_t m_lower = 0;
        std::size_t m_upper = 0;
    };

    // Operands go on one Formula::Builder: a frame leaves its result on top,
    // and a binary rule's left operand waits below its right one. Building
    // with make_binary instead copied the operands at every level, which cost
    // time quadratic in the nesting depth.
    Formula parse_expr() {
        std::vector<Frame> stack(1);
        Formula::Builder out;
        while (!stack.empty()) {
            const std::optional<Rule> callee = step(stack.back(), out);
            if (callee) {
                Frame frame;
                frame.m_rule = *callee;
                stack.push_back(frame);
            } else {
                stack.pop_back();
            }
        }
        assert(out.size() == 1);
        return out.pop();
    }

    // Advances @p frame until it calls a rule or returns. Returns the rule to
    // call, having recorded in the frame where to resume; or std::nullopt
    // with the frame's result on top of @p out. On resumption the callee's
    // result is on top of @p out.
    std::optional<Rule> step(Frame& frame, Formula::Builder& out) {
        switch (frame.m_rule) {
            case Rule::Iff:
                return step_left_chain(frame, out, Rule::Implies,
                                       Formula::Kind::Iff,
                                       [this] { return accept(Tok::Iff); });
            case Rule::Implies:
                if (frame.m_stage == 0) {
                    frame.m_stage = 1;
                    return Rule::Or;
                }
                if (frame.m_stage == 1) {
                    if (accept(Tok::Implies)) {
                        frame.m_stage = 2;
                        return Rule::Implies;
                    }
                    return std::nullopt;
                }
                out.binary(Formula::Kind::Implies);
                return std::nullopt;
            case Rule::Or:
                return step_left_chain(
                    frame, out, Rule::And, Formula::Kind::Or,
                    [this] { return accept_either(Tok::Or, Tok::OrOr); });
            case Rule::And:
                return step_left_chain(
                    frame, out, Rule::Until, Formula::Kind::And,
                    [this] { return accept_either(Tok::And, Tok::AndAnd); });
            case Rule::Until:
                return step_until(frame, out);
            case Rule::Unary:
                return step_unary(frame, out);
        }
        __builtin_unreachable();
    }

    // `@` and `'` mark bus access and primed signals. Both may follow a signal
    // name as well as open one, so this is checked in more than one place.
    void reject_signal_access() const {
        if (peek().m_type == Tok::At || peek().m_type == Tok::Prime) {
            reject_construct("primed/bus-access signal syntax");
        }
    }

    // Full-format syntax that can only appear where an operand may start.
    // The `&&[...]`/`||[...]` loop aggregates are rejected here rather than in
    // parse_or/parse_and, where the same two tokens are ordinary connectives.
    void reject_unsupported_operand() const {
        if ((peek().m_type == Tok::AndAnd || peek().m_type == Tok::OrOr) &&
            peek(1).m_type == Tok::LBracket) {
            reject_construct("loop aggregate");
        }
        reject_signal_access();
    }

    bool accept_either(Tok first, Tok second) {
        if (peek().m_type == first || peek().m_type == second) {
            advance();
            return true;
        }
        return false;
    }

    // A left-associative chain: operand (connective operand)*.
    template <typename Connective>
    static std::optional<Rule> step_left_chain(Frame& frame,
                                               Formula::Builder& out,
                                               Rule operand, Formula::Kind kind,
                                               Connective connective) {
        if (frame.m_stage == 0) {
            frame.m_stage = 1;
            return operand;
        }
        if (frame.m_stage == 2) {
            out.binary(kind);
        }
        if (connective()) {
            frame.m_stage = 2;
            return operand;
        }
        return std::nullopt;
    }

    std::optional<Rule> step_until(Frame& frame, Formula::Builder& out) {
        if (frame.m_stage == 0) {
            frame.m_stage = 1;
            return Rule::Unary;
        }
        if (frame.m_stage == 2) {
            out.binary(frame.m_kind);
            return std::nullopt;
        }
        if (peek().m_type == Tok::Ident &&
            (peek().m_text == "U" || peek().m_text == "R" ||
             peek().m_text == "W")) {
            const std::string op_text = advance().m_text;
            frame.m_kind = Formula::Kind::Until;
            if (op_text == "R") {
                frame.m_kind = Formula::Kind::Release;
            } else if (op_text == "W") {
                frame.m_kind = Formula::Kind::WeakUntil;
            }
            frame.m_stage = 2;
            return Rule::Until;
        }
        return std::nullopt;
    }

    std::optional<Rule> step_unary(Frame& frame, Formula::Builder& out) {
        switch (frame.m_after) {
            case After::Start:
                return start_unary(frame, out);
            case After::Unary:
                out.unary(frame.m_kind);
                return std::nullopt;
            case After::NextN:
                nest_next(out, frame.m_lower);
                return std::nullopt;
            case After::Bounded:
                expand_bounded(out, frame.m_kind, frame.m_lower, frame.m_upper);
                return std::nullopt;
            case After::Paren:
                expect(Tok::RParen, "')'");
                return std::nullopt;
        }
        __builtin_unreachable();
    }

    std::optional<Rule> start_unary(Frame& frame, Formula::Builder& out) {
        reject_unsupported_operand();
        if (accept(Tok::Not)) {
            frame.m_kind = Formula::Kind::Not;
            frame.m_after = After::Unary;
            return Rule::Unary;
        }
        if (peek().m_type == Tok::Ident) {
            const std::string& text = peek().m_text;
            if (text == "X") {
                advance();
                start_next(frame);
                return Rule::Unary;
            }
            if (text == "F" || text == "G") {
                const Formula::Kind kind = text == "F"
                                               ? Formula::Kind::Eventually
                                               : Formula::Kind::Globally;
                advance();
                start_bounded(frame, kind);
                return Rule::Unary;
            }
        }
        if (accept(Tok::LParen)) {
            frame.m_after = After::Paren;
            return Rule::Iff;
        }
        out.push(parse_operand());
        return std::nullopt;
    }

    // X phi, or X[n] phi expanded to n nested Next.
    void start_next(Frame& frame) {
        if (accept(Tok::LBracket)) {
            frame.m_lower = parse_bound_number();
            expect(Tok::RBracket, "']'");
            frame.m_after = After::NextN;
            return;
        }
        frame.m_kind = Formula::Kind::Next;
        frame.m_after = After::Unary;
    }

    // F phi / G phi, or F[a..b] / G[a..b] expanded to an Or/And of X-chains.
    void start_bounded(Frame& frame, Formula::Kind unary_kind) {
        frame.m_kind = unary_kind;
        if (!accept(Tok::LBracket)) {
            frame.m_after = After::Unary;
            return;
        }
        const std::size_t lower = parse_bound_number();
        std::size_t upper = lower;
        if (accept(Tok::DotDot)) {
            upper = parse_bound_number();
        }
        expect(Tok::RBracket, "']'");
        if (lower > upper) {
            throw std::invalid_argument(
                "TLSF parse error: bounded operator lower bound exceeds upper "
                "bound");
        }
        frame.m_lower = lower;
        frame.m_upper = upper;
        frame.m_after = After::Bounded;
    }

    // Replaces the operand on top of @p out with its expansion, the X-chains
    // of lengths lower..upper joined left to right.
    static void expand_bounded(Formula::Builder& out, Formula::Kind unary_kind,
                               std::size_t lower, std::size_t upper) {
        const Formula::Kind combine = (unary_kind == Formula::Kind::Globally)
                                          ? Formula::Kind::And
                                          : Formula::Kind::Or;
        if (lower == upper) {
            // One chain: extend the operand in place rather than copy it,
            // which would cost its size at every level of `F[1] F[1] ...`.
            nest_next(out, lower);
            return;
        }
        const Formula operand = out.pop();
        for (std::size_t i = lower; i <= upper; ++i) {
            out.push(operand);
            nest_next(out, i);
            if (i > lower) {
                out.binary(combine);
            }
        }
    }

    std::size_t parse_bound_number() {
        const Token number = expect(Tok::Number, "a bound (integer)");
        std::size_t value = 0;
        try {
            value = static_cast<std::size_t>(std::stoull(number.m_text));
        } catch (const std::exception&) {
            throw std::invalid_argument("TLSF parse error: invalid bound '" +
                                        number.m_text + "'");
        }
        if (value > k_max_bound_expansion) {
            throw std::invalid_argument(
                "TLSF parse error: bounded operator bound " + number.m_text +
                " exceeds maximum expansion of " +
                std::to_string(k_max_bound_expansion));
        }
        return value;
    }

    static void nest_next(Formula::Builder& out, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            out.unary(Formula::Kind::Next);
        }
    }

    // An operand that is not parenthesised: a constant or a signal.
    Formula parse_operand() {
        reject_unsupported_operand();
        if (peek().m_type == Tok::Ident) {
            return parse_ident_operand();
        }
        throw std::invalid_argument("TLSF parse error: unexpected token '" +
                                    peek().m_text +
                                    "' where an expression was expected");
    }

    Formula parse_ident_operand() {
        const Token token = advance();
        if (token.m_text == "true" || token.m_text == "false") {
            return Formula(token.m_text);
        }
        if (is_ltl_operator_ident(token.m_text)) {
            throw std::invalid_argument("TLSF parse error: operator '" +
                                        token.m_text +
                                        "' used where an operand was expected");
        }
        reject_signal_access();
        if (peek().m_type == Tok::LBracket) {
            reject_construct("bus access");
        }
        return Formula::make_atom(token.m_text);
    }
};

}  // namespace

Specification parse(const std::string& text) {
    Parser parser(internal::tokenize(text));
    return parser.parse();
}

}  // namespace tlsf
