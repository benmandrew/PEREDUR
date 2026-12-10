// Lexer and recursive-descent parser for the subset of Spectra that SYNTECH
// uses, ported from the Python importer of #358, since removed. Precedence,
// lowest first, follows Spectra's grammar: -> (right associative), <->, | and
// xor,
// &, relations, mod, + -, * /, the binary past operators, then the unary
// operators. A quantifier `forall x in T. e` takes the whole expression after
// its dot.

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/reader.hpp"

namespace spectra::internal {

namespace {

enum class TokKind : std::uint8_t { Num, Id, Str, Op, End };

struct Token {
    TokKind m_kind = TokKind::End;
    std::string m_text;
    // The token's place in the source, comments counted: [m_begin, m_end).
    std::size_t m_begin = 0;
    std::size_t m_end = 0;
};

// Text with its comments removed, with the source offset of each character
// kept, so that a token can name its place in the source.
struct Stripped {
    std::string m_text;
    std::vector<std::size_t> m_origin;

    void keep(char chr, std::size_t origin) {
        m_text.push_back(chr);
        m_origin.push_back(origin);
    }
};

// `/* */` comments, keeping their line breaks, as the Python importer does.
Stripped strip_block_comments(const std::string& text) {
    Stripped out;
    out.m_text.reserve(text.size());
    out.m_origin.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        if (text.compare(pos, 2, "/*") == 0) {
            const std::size_t end = text.find("*/", pos + 2);
            const std::size_t stop =
                end == std::string::npos ? text.size() : end + 2;
            for (std::size_t i = pos; i < stop; ++i) {
                if (text[i] == '\n') {
                    out.keep('\n', i);
                }
            }
            if (end == std::string::npos) {
                // As the regex leaves an unterminated `/*` in place.
                for (std::size_t i = pos; i < text.size(); ++i) {
                    out.keep(text[i], i);
                }
                break;
            }
            pos = stop;
            continue;
        }
        out.keep(text[pos], pos);
        ++pos;
    }
    return out;
}

// `//` and `--` comments, removed in that order, keeping line breaks.
Stripped strip_line_comments(Stripped out) {
    for (const char* marker : {"//", "--"}) {
        Stripped line_free;
        line_free.m_text.reserve(out.m_text.size());
        line_free.m_origin.reserve(out.m_text.size());
        std::size_t index = 0;
        while (index < out.m_text.size()) {
            if (out.m_text.compare(index, 2, marker) == 0) {
                const std::size_t newline = out.m_text.find('\n', index);
                index =
                    newline == std::string::npos ? out.m_text.size() : newline;
                continue;
            }
            line_free.keep(out.m_text[index], out.m_origin[index]);
            ++index;
        }
        out = std::move(line_free);
    }
    return out;
}

Stripped strip_comments(const std::string& text) {
    return strip_line_comments(strip_block_comments(text));
}

bool is_ident_start(char chr) {
    return std::isalpha(static_cast<unsigned char>(chr)) != 0 || chr == '_';
}

bool is_ident_char(char chr) {
    return std::isalnum(static_cast<unsigned char>(chr)) != 0 || chr == '_';
}

bool is_digit_char(char chr) {
    return std::isdigit(static_cast<unsigned char>(chr)) != 0;
}

bool is_space_char(char chr) {
    return std::isspace(static_cast<unsigned char>(chr)) != 0;
}

// The end of the run of characters from @p pos on that satisfy @p keep.
std::size_t run_end(const std::string& text, std::size_t pos,
                    bool (*keep)(char)) {
    while (pos < text.size() && keep(text[pos])) {
        ++pos;
    }
    return pos;
}

// Reads a number, identifier or string at @p pos. Returns false when the
// character starts none of them.
bool lex_word(const std::string& text, std::size_t& pos,
              std::vector<Token>& tokens) {
    const char chr = text[pos];
    if (is_digit_char(chr)) {
        const std::size_t end = run_end(text, pos, is_digit_char);
        tokens.push_back({TokKind::Num, text.substr(pos, end - pos)});
        pos = end;
        return true;
    }
    if (is_ident_start(chr)) {
        const std::size_t end = run_end(text, pos, is_ident_char);
        tokens.push_back({TokKind::Id, text.substr(pos, end - pos)});
        pos = end;
        return true;
    }
    if (chr == '"') {
        const std::size_t end = text.find('"', pos + 1);
        if (end == std::string::npos) {
            throw std::invalid_argument("unterminated string");
        }
        tokens.push_back({TokKind::Str, text.substr(pos, end - pos + 1)});
        pos = end + 1;
        return true;
    }
    return false;
}

// Reads an operator at @p pos, the longest spelling first.
bool lex_operator(const std::string& text, std::size_t& pos,
                  std::vector<Token>& tokens) {
    static const std::vector<std::string> k_long_ops = {
        "<->", "->", "!=", "<=", ">=", ":=", ".."};
    static const std::string k_short_ops = "=<>!&|+-*/%()[]{},;:.";
    for (const std::string& oper : k_long_ops) {
        if (text.compare(pos, oper.size(), oper) == 0) {
            tokens.push_back({TokKind::Op, oper});
            pos += oper.size();
            return true;
        }
    }
    if (k_short_ops.find(text[pos]) != std::string::npos) {
        tokens.push_back({TokKind::Op, std::string(1, text[pos])});
        ++pos;
        return true;
    }
    return false;
}

std::vector<Token> tokenize(const std::string& source) {
    const Stripped stripped = strip_comments(source);
    const std::string& text = stripped.m_text;
    std::vector<Token> tokens;
    std::size_t pos = 0;
    while (true) {
        pos = run_end(text, pos, is_space_char);
        if (pos >= text.size()) {
            break;
        }
        const std::size_t start = pos;
        if (lex_word(text, pos, tokens) || lex_operator(text, pos, tokens)) {
            tokens.back().m_begin = stripped.m_origin[start];
            tokens.back().m_end = stripped.m_origin[pos - 1] + 1;
            continue;
        }
        constexpr std::size_t k_context = 20;
        throw std::invalid_argument("cannot read '" +
                                    text.substr(pos, k_context) + "'");
    }
    return tokens;
}

ExprPtr make_expr(Expr expr) {
    return std::make_shared<const Expr>(std::move(expr));
}

ExprPtr node(Expr::Op oper, std::vector<ExprPtr> args,
             std::string name = std::string()) {
    Expr expr;
    expr.m_op = oper;
    expr.m_args = std::move(args);
    expr.m_name = std::move(name);
    return make_expr(std::move(expr));
}

ExprPtr binary(const std::string& oper, ExprPtr lhs, ExprPtr rhs) {
    return node(Expr::Op::Binary, {std::move(lhs), std::move(rhs)}, oper);
}

// The spellings of the binary and unary past operators, by the operator they
// stand for.
const char* past_binary_name(const std::string& text) {
    if (text == "SINCE" || text == "S") {
        return "SINCE";
    }
    if (text == "TRIGGERED" || text == "T") {
        return "TRIGGERED";
    }
    return nullptr;
}

const char* past_unary_name(const std::string& text) {
    if (text == "ONCE" || text == "O") {
        return "ONCE";
    }
    if (text == "HISTORICALLY" || text == "H") {
        return "HISTORICALLY";
    }
    return nullptr;
}

std::optional<ConstraintKind> constraint_kind_word(const std::string& text) {
    if (text == "G" || text == "alw" || text == "always") {
        return ConstraintKind::Safety;
    }
    if (text == "GF" || text == "alwEv" || text == "alwaysEventually") {
        return ConstraintKind::Justice;
    }
    if (text == "ini" || text == "initially") {
        return ConstraintKind::Ini;
    }
    return std::nullopt;
}

class Parser {
   public:
    explicit Parser(std::vector<Token> tokens) : m_toks(std::move(tokens)) {}

    File file();

   private:
    bool declaration(File& out, const std::string& keyword);
    bool behaviour(File& out, const std::string& keyword);

    std::vector<Token> m_toks;
    std::size_t m_pos = 0;
    std::size_t m_depth = 0;

    // Counts one level of nesting for as long as it lives, and refuses a
    // level past k_max_depth, so that deep nesting fails cleanly instead of
    // overflowing the stack here or in the lowering, which recurses as deep.
    class Nest {
       public:
        explicit Nest(std::size_t& depth) : m_depth(depth) {
            constexpr std::size_t k_max_depth = 400;
            if (++m_depth > k_max_depth) {
                --m_depth;
                throw std::invalid_argument("expression nested too deep");
            }
        }
        ~Nest() { --m_depth; }
        Nest(const Nest&) = delete;
        Nest& operator=(const Nest&) = delete;
        Nest(Nest&&) = delete;
        Nest& operator=(Nest&&) = delete;

       private:
        std::size_t& m_depth;
    };

    [[nodiscard]] const Token& peek(std::size_t ahead = 0) const {
        static const Token k_end;
        const std::size_t index = m_pos + ahead;
        return index < m_toks.size() ? m_toks[index] : k_end;
    }

    [[nodiscard]] bool at(const char* value, std::size_t ahead = 0) const {
        const Token& tok = peek(ahead);
        return tok.m_kind != TokKind::End && tok.m_text == value;
    }

    std::string take() {
        const Token& tok = peek();
        if (tok.m_kind == TokKind::End) {
            throw std::invalid_argument("unexpected end of file");
        }
        ++m_pos;
        return tok.m_text;
    }

    std::string take(const char* value) {
        if (peek().m_kind == TokKind::End) {
            throw std::invalid_argument("unexpected end of file");
        }
        if (!at(value)) {
            throw std::invalid_argument(std::string("expected ") + value +
                                        ", found '" + peek().m_text + "'");
        }
        return take();
    }

    std::string take_kind(TokKind kind, const char* what) {
        if (peek().m_kind == TokKind::End) {
            throw std::invalid_argument("unexpected end of file");
        }
        if (peek().m_kind != kind) {
            throw std::invalid_argument(std::string("expected ") + what +
                                        ", found '" + peek().m_text + "'");
        }
        return take();
    }

    bool accept(const char* value) {
        if (at(value)) {
            ++m_pos;
            return true;
        }
        return false;
    }

    ExprPtr expr() {
        const Nest nest(m_depth);
        ExprPtr left = iff();
        if (accept("->") || accept("implies")) {
            return binary("->", std::move(left), expr());
        }
        return left;
    }

    ExprPtr iff() {
        ExprPtr left = disj();
        while (accept("<->") || accept("iff")) {
            left = binary("<->", std::move(left), disj());
        }
        return left;
    }

    ExprPtr disj() {
        ExprPtr left = conj();
        while (true) {
            if (accept("|") || accept("or")) {
                left = binary("|", std::move(left), conj());
            } else if (accept("xor")) {
                left = binary("xor", std::move(left), conj());
            } else {
                return left;
            }
        }
    }

    ExprPtr conj() {
        ExprPtr left = rel();
        while (accept("&") || accept("and")) {
            left = binary("&", std::move(left), rel());
        }
        return left;
    }

    ExprPtr rel() {
        ExprPtr left = remainder();
        for (const char* oper : {"=", "!=", "<=", ">=", "<", ">"}) {
            if (accept(oper)) {
                return binary(oper, std::move(left), remainder());
            }
        }
        return left;
    }

    ExprPtr remainder() {
        ExprPtr left = additive();
        if (accept("mod") || accept("%")) {
            return binary("mod", std::move(left), additive());
        }
        return left;
    }

    ExprPtr additive() {
        ExprPtr left = mult();
        while (at("+") || at("-")) {
            const std::string oper = take();
            left = binary(oper, std::move(left), mult());
        }
        return left;
    }

    ExprPtr mult() {
        ExprPtr left = past_binary();
        while (at("*") || at("/")) {
            const std::string oper = take();
            left = binary(oper, std::move(left), past_binary());
        }
        return left;
    }

    ExprPtr past_binary() {
        ExprPtr left = unary();
        while (peek().m_kind == TokKind::Id &&
               past_binary_name(peek().m_text) != nullptr) {
            const std::string oper = past_binary_name(take());
            left = node(Expr::Op::Past, {std::move(left), unary()}, oper);
        }
        return left;
    }

    ExprPtr unary() {
        const Nest nest(m_depth);
        if (accept("!") || accept("not")) {
            return node(Expr::Op::Not, {unary()});
        }
        if (accept("-")) {
            return node(Expr::Op::Neg, {unary()});
        }
        if (at("PREV") || at("Y")) {
            take();
            return node(Expr::Op::Prev, {unary()});
        }
        if (peek().m_kind == TokKind::Id &&
            past_unary_name(peek().m_text) != nullptr) {
            const std::string oper = past_unary_name(take());
            return node(Expr::Op::Past, {unary()}, oper);
        }
        if (at("forall") || at("exists")) {
            Expr quantifier;
            quantifier.m_op = Expr::Op::Quantifier;
            quantifier.m_name = take();
            quantifier.m_var = take_kind(TokKind::Id, "a variable");
            take("in");
            quantifier.m_type = std::make_shared<const TypeExpr>(type_expr());
            take(".");
            quantifier.m_args = {expr()};
            return make_expr(std::move(quantifier));
        }
        return primary();
    }

    ExprPtr primary() {
        const Token tok = peek();
        if (tok.m_kind == TokKind::Num) {
            take();
            Expr num;
            num.m_op = Expr::Op::Num;
            try {
                num.m_num = std::stoll(tok.m_text);
            } catch (const std::out_of_range&) {
                throw std::invalid_argument("number " + tok.m_text +
                                            " out of range");
            }
            return make_expr(std::move(num));
        }
        if (accept("(")) {
            ExprPtr inner = expr();
            take(")");
            return inner;
        }
        if (tok.m_kind != TokKind::Id) {
            throw std::invalid_argument("unexpected '" + tok.m_text +
                                        "' in an expression");
        }
        take();
        const std::string& value = tok.m_text;
        if (value == "TRUE" || value == "true" || value == "FALSE" ||
            value == "false") {
            Expr constant;
            constant.m_op = Expr::Op::Bool;
            constant.m_bool = value == "TRUE" || value == "true";
            return make_expr(std::move(constant));
        }
        if (value == "next") {
            take("(");
            ExprPtr inner = expr();
            take(")");
            return node(Expr::Op::Next, {std::move(inner)});
        }
        if (value == "regexp") {
            throw Unsupported("regexp");
        }
        if (accept("(")) {
            std::vector<ExprPtr> args;
            if (!at(")")) {
                args.push_back(expr());
                while (accept(",")) {
                    args.push_back(expr());
                }
            }
            take(")");
            return node(Expr::Op::Call, std::move(args), value);
        }
        ExprPtr out = node(Expr::Op::Id, {}, value);
        while (accept("[")) {
            ExprPtr index = expr();
            take("]");
            out = node(Expr::Op::Index, {std::move(out), std::move(index)});
        }
        return out;
    }

    // boolean, Int(lo..hi), {A, B} or an alias, then [n] dimensions.
    TypeExpr type_expr() {
        TypeExpr out;
        if (accept("boolean")) {
            out.m_kind = TypeExpr::Kind::Bool;
        } else if (accept("Int")) {
            take("(");
            out.m_kind = TypeExpr::Kind::Int;
            out.m_lo = expr();
            take("..");
            out.m_hi = expr();
            take(")");
        } else if (accept("{")) {
            out.m_kind = TypeExpr::Kind::Enum;
            out.m_values.push_back(take_kind(TokKind::Id, "a value"));
            while (accept(",")) {
                out.m_values.push_back(take_kind(TokKind::Id, "a value"));
            }
            take("}");
        } else {
            out.m_kind = TypeExpr::Kind::Alias;
            out.m_alias = take_kind(TokKind::Id, "a type");
        }
        while (accept("[")) {
            out.m_dims.push_back(expr());
            take("]");
        }
        return out;
    }

    KindedExpr constraint_body() {
        if (at("trig")) {
            throw Unsupported("trig");
        }
        KindedExpr out;
        if (at("G") && at("F", 1)) {
            m_pos += 2;
            out.m_kind = ConstraintKind::Justice;
        } else {
            const std::optional<ConstraintKind> word =
                peek().m_kind == TokKind::Id
                    ? constraint_kind_word(peek().m_text)
                    : std::nullopt;
            if (word.has_value()) {
                ++m_pos;
                out.m_kind = word.value();
            } else {
                out.m_kind = ConstraintKind::Ini;
            }
        }
        out.m_expr = expr();
        take(";");
        return out;
    }

    // A `name:` label before a constraint or weight.
    [[nodiscard]] bool at_label() const {
        return peek().m_kind == TokKind::Id && at(":", 1);
    }

    Pattern pattern() {
        Pattern out;
        out.m_name = take_kind(TokKind::Id, "a pattern name");
        take("(");
        while (!at(")")) {
            out.m_params.push_back(take_kind(TokKind::Id, "a parameter"));
            accept(",");
        }
        take(")");
        take("{");
        while (!accept("}")) {
            if (accept("var")) {
                TypeExpr type = type_expr();
                out.m_vars.emplace_back(take_kind(TokKind::Id, "a variable"),
                                        std::move(type));
                take(";");
            } else {
                out.m_constraints.push_back(constraint_body());
            }
        }
        return out;
    }

    Predicate predicate() {
        Predicate out;
        take("(");
        while (!at(")")) {
            type_expr();
            out.m_params.push_back(take_kind(TokKind::Id, "a parameter"));
            accept(",");
        }
        take(")");
        if (accept("{")) {
            out.m_body = expr();
            accept(";");
            take("}");
        } else {
            take(":");
            out.m_body = expr();
            take(";");
        }
        return out;
    }
};

// Declarations that name something: imports, types, variables, defines and
// predicates. Returns false when @p keyword starts none of them.
bool Parser::declaration(File& out, const std::string& keyword) {
    if (keyword == "import") {
        const std::string path = take_kind(TokKind::Str, "a string");
        out.m_imports.push_back(path.substr(1, path.size() - 2));
    } else if (keyword == "module" || keyword == "spec") {
        out.m_name = take_kind(TokKind::Id, "a name");
        accept(";");
    } else if (keyword == "type") {
        std::string name = take_kind(TokKind::Id, "a type name");
        take("=");
        out.m_types.emplace_back(std::move(name), type_expr());
        accept(";");
    } else if (keyword == "env" || keyword == "sys" || keyword == "aux") {
        accept("keep");
        TypeExpr type = type_expr();
        std::string name = take_kind(TokKind::Id, "a variable");
        take(";");
        out.m_vars.push_back({keyword, std::move(name), std::move(type)});
    } else if (keyword == "define") {
        while (peek().m_kind == TokKind::Id && at(":=", 1)) {
            std::string name = take();
            take(":=");
            out.m_defines.emplace_back(std::move(name), expr());
            take(";");
        }
    } else if (keyword == "predicate") {
        std::string name = take_kind(TokKind::Id, "a predicate name");
        out.m_predicates.emplace_back(std::move(name), predicate());
    } else {
        return false;
    }
    return true;
}

// Constraints, monitors, patterns and weights. Returns false when @p keyword
// starts none of them.
bool Parser::behaviour(File& out, const std::string& keyword) {
    if (keyword == "monitor") {
        Monitor monitor;
        monitor.m_type = type_expr();
        monitor.m_name = take_kind(TokKind::Id, "a monitor name");
        take("{");
        while (!accept("}")) {
            monitor.m_constraints.push_back(constraint_body());
        }
        out.m_monitors.push_back(std::move(monitor));
    } else if (keyword == "pattern") {
        out.m_patterns.push_back(pattern());
    } else if (keyword == "weight") {
        // Only Spectra's quantitative synthesis reads a weight.
        if (at_label()) {
            m_pos += 2;
        }
        accept("-");
        take_kind(TokKind::Num, "a number");
        expr();
        take(";");
    } else if (keyword == "asm" || keyword == "assumption" ||
               keyword == "gar" || keyword == "guarantee") {
        Constraint constraint;
        constraint.m_assumption = keyword == "asm" || keyword == "assumption";
        constraint.m_begin = m_toks[m_pos - 1].m_begin;
        if (at_label()) {
            constraint.m_name = take();
            take(":");
        }
        constraint.m_body_begin = peek().m_begin;
        constraint.m_body = constraint_body();
        constraint.m_end = m_toks[m_pos - 1].m_end;
        out.m_constraints.push_back(std::move(constraint));
    } else {
        return false;
    }
    return true;
}

File Parser::file() {
    File out;
    while (peek().m_kind != TokKind::End) {
        const std::string keyword = take();
        if (declaration(out, keyword) || behaviour(out, keyword)) {
            continue;
        }
        if (keyword == "counter" || keyword == "trig" || keyword == "regexp") {
            throw Unsupported(keyword);
        }
        throw std::invalid_argument("unexpected '" + keyword +
                                    "' at the top level");
    }
    return out;
}

// Structural equality of two expressions, a name mapped by @p rename on each
// side first.
using Renaming = std::vector<std::pair<std::string, std::string>>;

std::string renamed(const std::string& name, const Renaming& rename) {
    for (const auto& [from_name, to_name] : rename) {
        if (from_name == name) {
            return to_name;
        }
    }
    return name;
}

bool same_type(const TypeExpr& lhs, const TypeExpr& rhs);

bool same_expr(const ExprPtr& lhs, const ExprPtr& rhs, const Renaming& lnames,
               const Renaming& rnames) {
    if (lhs == nullptr || rhs == nullptr) {
        return lhs == rhs;
    }
    if (lhs->m_op != rhs->m_op || lhs->m_num != rhs->m_num ||
        lhs->m_bool != rhs->m_bool ||
        lhs->m_args.size() != rhs->m_args.size() || lhs->m_var != rhs->m_var) {
        return false;
    }
    const bool is_id = lhs->m_op == Expr::Op::Id;
    if ((is_id ? renamed(lhs->m_name, lnames) : lhs->m_name) !=
        (is_id ? renamed(rhs->m_name, rnames) : rhs->m_name)) {
        return false;
    }
    if ((lhs->m_type == nullptr) != (rhs->m_type == nullptr) ||
        (lhs->m_type != nullptr && !same_type(*lhs->m_type, *rhs->m_type))) {
        return false;
    }
    for (std::size_t i = 0; i < lhs->m_args.size(); ++i) {
        if (!same_expr(lhs->m_args[i], rhs->m_args[i], lnames, rnames)) {
            return false;
        }
    }
    return true;
}

bool same_type(const TypeExpr& lhs, const TypeExpr& rhs) {
    if (lhs.m_kind != rhs.m_kind || lhs.m_values != rhs.m_values ||
        lhs.m_alias != rhs.m_alias || lhs.m_dims.size() != rhs.m_dims.size() ||
        !same_expr(lhs.m_lo, rhs.m_lo, {}, {}) ||
        !same_expr(lhs.m_hi, rhs.m_hi, {}, {})) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.m_dims.size(); ++i) {
        if (!same_expr(lhs.m_dims[i], rhs.m_dims[i], {}, {})) {
            return false;
        }
    }
    return true;
}

Renaming positional_names(const Pattern& pattern) {
    Renaming out;
    for (std::size_t i = 0; i < pattern.m_params.size(); ++i) {
        out.emplace_back(pattern.m_params[i], "#param" + std::to_string(i));
    }
    for (std::size_t j = 0; j < pattern.m_vars.size(); ++j) {
        out.emplace_back(pattern.m_vars[j].first, "#var" + std::to_string(j));
    }
    return out;
}

}  // namespace

File parse_file(const std::string& text) {
    return Parser(tokenize(text)).file();
}

bool same_pattern_shape(const Pattern& lhs, const Pattern& rhs) {
    if (lhs.m_params.size() != rhs.m_params.size() ||
        lhs.m_vars.size() != rhs.m_vars.size() ||
        lhs.m_constraints.size() != rhs.m_constraints.size()) {
        return false;
    }
    for (std::size_t j = 0; j < lhs.m_vars.size(); ++j) {
        if (!same_type(lhs.m_vars[j].second, rhs.m_vars[j].second)) {
            return false;
        }
    }
    const Renaming lnames = positional_names(lhs);
    const Renaming rnames = positional_names(rhs);
    for (std::size_t i = 0; i < lhs.m_constraints.size(); ++i) {
        if (lhs.m_constraints[i].m_kind != rhs.m_constraints[i].m_kind ||
            !same_expr(lhs.m_constraints[i].m_expr, rhs.m_constraints[i].m_expr,
                       lnames, rnames)) {
            return false;
        }
    }
    return true;
}

}  // namespace spectra::internal
