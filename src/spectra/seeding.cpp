// Seeded faults over a parsed Spectra file, mirroring tlsf::seeded_edits
// (src/tlsf/seeding.cpp) on the Spectra syntax tree, and the splice that
// writes a mutant back as Spectra. See "Seeded faults" in
// docs/dev/spectra.md.

#include "spectra/seeding.hpp"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/edits.hpp"
#include "spectra/lowering.hpp"
#include "tlsf/seeding.hpp"

namespace spectra {

namespace internal {

namespace {

// A domain bigger than this gives its comparisons the neighbouring values
// and the bounds alone in `change-value`, and none of its literals to
// `narrow-literal` and `widen-literal`.
constexpr std::int64_t k_max_values = 64;

std::string print_type(const TypeExpr& type) {
    std::string out;
    switch (type.m_kind) {
        case TypeExpr::Kind::Bool:
            out = "boolean";
            break;
        case TypeExpr::Kind::Int:
            out = "Int(" + print_expr(*type.m_lo) + ".." +
                  print_expr(*type.m_hi) + ")";
            break;
        case TypeExpr::Kind::Enum: {
            out = "{";
            for (std::size_t i = 0; i < type.m_values.size(); ++i) {
                out += (i == 0 ? "" : ", ") + type.m_values[i];
            }
            out += "}";
            break;
        }
        case TypeExpr::Kind::Alias:
            out = type.m_alias;
            break;
    }
    for (const ExprPtr& dim : type.m_dims) {
        out += "[" + print_expr(*dim) + "]";
    }
    return out;
}

bool is_word_char(char chr) {
    return std::isalnum(static_cast<unsigned char>(chr)) != 0 || chr == '_';
}

// Whether @p text starts with a word the parser would read as a constraint's
// kind, such as a variable named `F` after `G`.
bool starts_with_kind_word(const std::string& text) {
    std::size_t end = 0;
    while (end < text.size() && is_word_char(text[end])) {
        ++end;
    }
    static const std::set<std::string> k_words = {
        "G",   "F",         "GF",  "alw", "always", "alwEv", "alwaysEventually",
        "ini", "initially", "trig"};
    return k_words.count(text.substr(0, end)) != 0;
}

ExprPtr make(Expr expr) {
    return std::make_shared<const Expr>(std::move(expr));
}

ExprPtr make_node(Expr::Op oper, std::vector<ExprPtr> args,
                  std::string name = std::string()) {
    Expr expr;
    expr.m_op = oper;
    expr.m_args = std::move(args);
    expr.m_name = std::move(name);
    return make(std::move(expr));
}

ExprPtr make_id(const std::string& name) {
    return make_node(Expr::Op::Id, {}, name);
}

ExprPtr make_int(std::int64_t value) {
    Expr num;
    num.m_op = Expr::Op::Num;
    num.m_num = value < 0 ? -value : value;
    const ExprPtr out = make(std::move(num));
    return value < 0 ? make_node(Expr::Op::Neg, {out}) : out;
}

std::optional<std::int64_t> int_of(const Expr& expr) {
    if (expr.m_op == Expr::Op::Num) {
        return expr.m_num;
    }
    if (expr.m_op == Expr::Op::Neg && expr.m_args[0]->m_op == Expr::Op::Num) {
        return -expr.m_args[0]->m_num;
    }
    return std::nullopt;
}

ExprPtr with_arg(const Expr& expr, std::size_t index, ExprPtr arg) {
    Expr copy = expr;
    copy.m_args[index] = std::move(arg);
    return make(std::move(copy));
}

std::size_t next_depth(const Expr& expr) {
    std::size_t deepest = 0;
    for (const ExprPtr& arg : expr.m_args) {
        const std::size_t depth = next_depth(*arg);
        deepest = depth > deepest ? depth : deepest;
    }
    return deepest + (expr.m_op == Expr::Op::Next ? 1 : 0);
}

// Which way replacing a node by a stronger one moves the whole constraint,
// as in src/tlsf/seeding.cpp.
enum class Polarity : std::uint8_t { Positive, Negative, Indeterminate };

Polarity flip(Polarity polarity) {
    switch (polarity) {
        case Polarity::Positive:
            return Polarity::Negative;
        case Polarity::Negative:
            return Polarity::Positive;
        default:
            return Polarity::Indeterminate;
    }
}

// A literal: a Boolean variable or define, possibly negated, or a
// comparison of a scalar variable, possibly under `next`, with a value.
struct Literal {
    // Null for a define.
    const VarInfo* m_var = nullptr;
    std::string m_name;
    bool m_cmp = false;
    bool m_negated = false;
    bool m_next = false;
    bool m_var_left = true;
    ExprPtr m_value;
};

ExprPtr build(const Literal& lit) {
    if (!lit.m_cmp) {
        const ExprPtr atom = make_id(lit.m_name);
        return lit.m_negated ? make_node(Expr::Op::Not, {atom}) : atom;
    }
    ExprPtr side = make_id(lit.m_name);
    if (lit.m_next) {
        side = make_node(Expr::Op::Next, {side});
    }
    const char* oper = lit.m_negated ? "!=" : "=";
    return lit.m_var_left
               ? make_node(Expr::Op::Binary, {side, lit.m_value}, oper)
               : make_node(Expr::Op::Binary, {lit.m_value, side}, oper);
}

bool same_type(const ResolvedType& lhs, const ResolvedType& rhs) {
    return lhs.m_kind == rhs.m_kind && lhs.m_dims == rhs.m_dims &&
           lhs.m_values == rhs.m_values &&
           (lhs.m_kind != TypeExpr::Kind::Int ||
            (lhs.m_lo == rhs.m_lo && lhs.m_hi == rhs.m_hi));
}

bool small_domain(const ResolvedType& type) {
    return type.m_kind == TypeExpr::Kind::Enum ||
           (type.m_kind == TypeExpr::Kind::Int &&
            type.m_hi - type.m_lo < k_max_values);
}

// Every value of a small domain, in order.
std::vector<ExprPtr> domain_values(const ResolvedType& type) {
    std::vector<ExprPtr> out;
    if (type.m_kind == TypeExpr::Kind::Enum) {
        for (const std::string& value : type.m_values) {
            out.push_back(make_id(value));
        }
    } else if (type.m_kind == TypeExpr::Kind::Int && small_domain(type)) {
        for (std::int64_t value = type.m_lo; value <= type.m_hi; ++value) {
            out.push_back(make_int(value));
        }
    }
    return out;
}

bool is_value_of(const ResolvedType& type, const Expr& expr) {
    if (type.m_kind == TypeExpr::Kind::Enum) {
        if (expr.m_op != Expr::Op::Id) {
            return false;
        }
        return std::find(type.m_values.begin(), type.m_values.end(),
                         expr.m_name) != type.m_values.end();
    }
    if (type.m_kind == TypeExpr::Kind::Int) {
        const std::optional<std::int64_t> value = int_of(expr);
        return value && *value >= type.m_lo && *value <= type.m_hi;
    }
    return false;
}

// The values `change-value` may put in place of @p current: every other one
// of a small domain, else the bounds and the neighbours.
std::vector<ExprPtr> other_values(const ResolvedType& type,
                                  const Expr& current) {
    const std::string shown = print_expr(current);
    std::vector<ExprPtr> candidates;
    if (small_domain(type)) {
        candidates = domain_values(type);
    } else {
        const std::int64_t value = int_of(current).value_or(type.m_lo);
        for (const std::int64_t near :
             {type.m_lo, value - 1, value + 1, type.m_hi}) {
            if (near >= type.m_lo && near <= type.m_hi) {
                candidates.push_back(make_int(near));
            }
        }
    }
    std::vector<ExprPtr> out;
    std::set<std::string> seen{shown};
    for (ExprPtr& value : candidates) {
        if (seen.insert(print_expr(*value)).second) {
            out.push_back(std::move(value));
        }
    }
    return out;
}

// One edited version of a (sub)expression and its class.
struct Variant {
    std::string m_edit;
    ExprPtr m_expr;
    tlsf::SeedRelation m_relation;
};

using Pool = std::vector<const VarInfo*>;

// The variables one constraint's edits draw from: m_literals for the `m` of
// `narrow-literal` and `widen-literal`, m_swaps for `swap-signal` in the
// current state, and m_swaps_next for it under `next`. A guarantee's three
// are one pool; an assumption's keep it a GR(1) assumption.
struct Pools {
    Pool m_literals;
    Pool m_swaps;
    Pool m_swaps_next;
};

class Seeder {
   public:
    explicit Seeder(const File& file) : m_file(file), m_low(file) {
        for (const VarInfo& var : m_low.m_vars) {
            if (var.m_type.m_dims.empty()) {
                m_vars.emplace(var.m_name, &var);
            }
        }
        for (const auto& [name, body] : file.m_defines) {
            if (is_boolean(name)) {
                m_bool_defines.insert(name);
            }
        }
        for (const auto& [name, predicate] : file.m_predicates) {
            m_predicates.insert(name);
        }
        for (const Constraint& constraint : file.m_constraints) {
            (constraint.m_assumption ? m_assumptions : m_guarantees)
                .insert(print_body(constraint.m_body));
        }
    }

    // The in-place edits of the constraint at m_constraints[@p index]. An
    // assumption's body is in negative position in the specification, so
    // its root is seeded at negative polarity: every class whose relation is
    // Stronger weakens the assumption, and none strengthens it.
    std::vector<AstEdit> edits(std::size_t index) {
        const Constraint& constraint = m_file.m_constraints.at(index);
        const bool assumption = constraint.m_assumption;
        const KindedExpr& body = constraint.m_body;
        const Pools pools = assumption ? assumption_pools(body.m_kind)
                                       : guarantee_pools(body.m_kind);
        const std::set<std::string>& others =
            assumption ? m_assumptions : m_guarantees;
        std::vector<Variant> variants;
        const bool pattern_call = body.m_expr->m_op == Expr::Op::Call &&
                                  m_predicates.count(body.m_expr->m_name) == 0;
        std::vector<AstEdit> out;
        std::set<std::string> seen{print_body(body)};
        const auto keep = [&](std::string edit, KindedExpr edited,
                              tlsf::SeedRelation relation) {
            assert(!is_gr1(body) || is_gr1(edited));
            assert(!assumption || adds_no_forbidden_read(m_file, body, edited));
            const std::string shown = print_body(edited);
            if (others.count(shown) != 0 || !seen.insert(shown).second) {
                return;
            }
            out.push_back(
                {index, std::move(edit), std::move(edited), false, relation});
        };
        if (!assumption && body.m_kind == ConstraintKind::Justice &&
            !pattern_call) {
            keep("justice-to-safety", {ConstraintKind::Safety, body.m_expr},
                 tlsf::SeedRelation::Stronger);
        }
        edits_of(body.m_expr,
                 assumption ? Polarity::Negative : Polarity::Positive, pools,
                 false, variants);
        for (Variant& variant : variants) {
            keep(std::move(variant.m_edit),
                 {body.m_kind, std::move(variant.m_expr)}, variant.m_relation);
        }
        return out;
    }

   private:
    const File& m_file;
    Lowering m_low;
    std::map<std::string, const VarInfo*> m_vars;
    std::set<std::string> m_bool_defines;
    std::set<std::string> m_predicates;
    std::set<std::string> m_guarantees;
    std::set<std::string> m_assumptions;

    // Whether the define @p name is Boolean. One the lowering cannot read
    // alone is no literal.
    bool is_boolean(const std::string& name) {
        try {
            const Value value = m_low.eval(*make_id(name), 0, internal::Env{});
            return std::holds_alternative<Fid>(value.m_value);
        } catch (const std::exception&) {
            return false;
        }
    }

    // The variables an edit of a guarantee of @p kind draws from, in
    // declaration order.
    [[nodiscard]] Pool pool_for(ConstraintKind kind) const {
        Pool pool;
        for (const VarInfo& var : m_low.m_vars) {
            const bool system = var.m_kind == "sys" || var.m_kind == "aux";
            const bool environment = var.m_kind == "env";
            if (var.m_type.m_dims.empty() &&
                (system || (environment && kind != ConstraintKind::Ini))) {
                pool.push_back(&var);
            }
        }
        return pool;
    }

    [[nodiscard]] Pools guarantee_pools(ConstraintKind kind) const {
        const Pool pool = pool_for(kind);
        return {pool, pool, pool};
    }

    // An assumption's pools: `m`, and a variable swapped under `next`, are
    // `env` variables, and a system variable in the current state of a
    // safety or justice assumption may be swapped for another of its kind.
    // So no edit makes an assumption read what GR(1) forbids it.
    [[nodiscard]] Pools assumption_pools(ConstraintKind kind) const {
        Pools pools;
        for (const VarInfo& var : m_low.m_vars) {
            if (!var.m_type.m_dims.empty()) {
                continue;
            }
            const bool system = var.m_kind == "sys" || var.m_kind == "aux";
            if (var.m_kind == "env") {
                pools.m_literals.push_back(&var);
                pools.m_swaps.push_back(&var);
                pools.m_swaps_next.push_back(&var);
            } else if (system && kind != ConstraintKind::Ini) {
                pools.m_swaps.push_back(&var);
            }
        }
        return pools;
    }

    [[nodiscard]] const VarInfo* scalar(const std::string& name) const {
        const auto found = m_vars.find(name);
        return found == m_vars.end() ? nullptr : found->second;
    }

    [[nodiscard]] std::optional<Literal> atom_literal(const Expr& expr) const {
        if (expr.m_op != Expr::Op::Id) {
            return std::nullopt;
        }
        if (const VarInfo* var = scalar(expr.m_name)) {
            if (var->m_type.m_kind == TypeExpr::Kind::Bool) {
                Literal lit;
                lit.m_var = var;
                lit.m_name = expr.m_name;
                return lit;
            }
            return std::nullopt;
        }
        if (m_bool_defines.count(expr.m_name) != 0) {
            Literal lit;
            lit.m_name = expr.m_name;
            return lit;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Literal> literal_of(const Expr& expr) const {
        if (std::optional<Literal> lit = atom_literal(expr)) {
            return lit;
        }
        if (expr.m_op == Expr::Op::Not) {
            std::optional<Literal> lit = atom_literal(*expr.m_args[0]);
            if (lit) {
                lit->m_negated = true;
            }
            return lit;
        }
        if (expr.m_op != Expr::Op::Binary ||
            (expr.m_name != "=" && expr.m_name != "!=")) {
            return std::nullopt;
        }
        for (const std::size_t side : {std::size_t{0}, std::size_t{1}}) {
            const Expr* var_side = expr.m_args[side].get();
            const bool next = var_side->m_op == Expr::Op::Next;
            if (next) {
                var_side = var_side->m_args[0].get();
            }
            if (var_side->m_op != Expr::Op::Id) {
                continue;
            }
            const VarInfo* var = scalar(var_side->m_name);
            if (var == nullptr ||
                !is_value_of(var->m_type, *expr.m_args[1 - side])) {
                continue;
            }
            Literal lit;
            lit.m_var = var;
            lit.m_name = var->m_name;
            lit.m_cmp = true;
            lit.m_negated = expr.m_name == "!=";
            lit.m_next = next;
            lit.m_var_left = side == 0;
            lit.m_value = expr.m_args[1 - side];
            return lit;
        }
        return std::nullopt;
    }

    // Every literal over a pool variable other than @p name, positive first.
    static std::vector<ExprPtr> other_literals(const Pool& pool,
                                               const std::string& name) {
        std::vector<ExprPtr> out;
        for (const VarInfo* var : pool) {
            if (var->m_name == name) {
                continue;
            }
            if (var->m_type.m_kind == TypeExpr::Kind::Bool) {
                const ExprPtr atom = make_id(var->m_name);
                out.push_back(atom);
                out.push_back(make_node(Expr::Op::Not, {atom}));
                continue;
            }
            for (const ExprPtr& value : domain_values(var->m_type)) {
                for (const char* oper : {"=", "!="}) {
                    out.push_back(make_node(
                        Expr::Op::Binary, {make_id(var->m_name), value}, oper));
                }
            }
        }
        return out;
    }

    static void literal_edits(const ExprPtr& expr, const Literal& lit,
                              Polarity polarity, const Pools& pools,
                              bool under_next, std::vector<Variant>& out) {
        if (polarity != Polarity::Indeterminate) {
            const bool narrow = polarity == Polarity::Positive;
            for (const ExprPtr& other :
                 other_literals(pools.m_literals, lit.m_name)) {
                out.push_back({narrow ? "narrow-literal" : "widen-literal",
                               make_node(Expr::Op::Binary, {expr, other},
                                         narrow ? "&" : "|"),
                               tlsf::SeedRelation::Stronger});
            }
        }
        Literal flipped = lit;
        flipped.m_negated = !lit.m_negated;
        out.push_back(
            {"flip-literal", build(flipped), tlsf::SeedRelation::Sideways});
        if (lit.m_cmp) {
            for (const ExprPtr& value :
                 other_values(lit.m_var->m_type, *lit.m_value)) {
                Literal changed = lit;
                changed.m_value = value;
                out.push_back({"change-value", build(changed),
                               tlsf::SeedRelation::Sideways});
            }
            if (lit.m_next) {
                Literal now = lit;
                now.m_next = false;
                out.push_back(
                    {"drop-next", build(now), tlsf::SeedRelation::Sideways});
            }
        }
        const Pool& swaps =
            under_next || lit.m_next ? pools.m_swaps_next : pools.m_swaps;
        for (const VarInfo* var : swap_targets(lit.m_var, swaps)) {
            Literal swapped = lit;
            swapped.m_var = var;
            swapped.m_name = var->m_name;
            out.push_back(
                {"swap-signal", build(swapped), tlsf::SeedRelation::Sideways});
        }
    }

    // The other variables of @p pool of @p var's kind and type, when @p var
    // is in it; none for a define (null).
    static std::vector<const VarInfo*> swap_targets(const VarInfo* var,
                                                    const Pool& pool) {
        std::vector<const VarInfo*> out;
        if (var == nullptr ||
            std::find(pool.begin(), pool.end(), var) == pool.end()) {
            return out;
        }
        for (const VarInfo* other : pool) {
            if (other != var && other->m_kind == var->m_kind &&
                same_type(other->m_type, var->m_type)) {
                out.push_back(other);
            }
        }
        return out;
    }

    static void binary_root_edits(const Expr& expr, Polarity polarity,
                                  std::vector<Variant>& out) {
        const std::string& oper = expr.m_name;
        const ExprPtr& left = expr.m_args[0];
        const ExprPtr& right = expr.m_args[1];
        if (polarity == Polarity::Positive) {
            if (oper == "|") {
                out.push_back(
                    {"drop-disjunct", left, tlsf::SeedRelation::Stronger});
                out.push_back(
                    {"drop-disjunct", right, tlsf::SeedRelation::Stronger});
            } else if (oper == "->") {
                out.push_back(
                    {"drop-antecedent", right, tlsf::SeedRelation::Stronger});
            }
        } else if (polarity == Polarity::Negative && oper == "&") {
            out.push_back(
                {"drop-conjunct", left, tlsf::SeedRelation::Stronger});
            out.push_back(
                {"drop-conjunct", right, tlsf::SeedRelation::Stronger});
        }
        if (oper == "->") {
            out.push_back({"reverse-implication",
                           make_node(Expr::Op::Binary, {right, left}, "->"),
                           tlsf::SeedRelation::Sideways});
        }
    }

    // Every single edit of @p ptr, its root's first and then its children's
    // left to right, each rebuilt into the whole. @p under_next: whether
    // @p ptr is under `next`.
    void edits_of(const ExprPtr& ptr, Polarity polarity, const Pools& pools,
                  bool under_next, std::vector<Variant>& out) const {
        const Expr& expr = *ptr;
        if (const std::optional<Literal> lit = literal_of(expr)) {
            literal_edits(ptr, *lit, polarity, pools, under_next, out);
            return;
        }
        std::vector<Polarity> polarities(expr.m_args.size(), polarity);
        switch (expr.m_op) {
            case Expr::Op::Not:
                polarities[0] = flip(polarity);
                break;
            case Expr::Op::Next:
                out.push_back({"drop-next", expr.m_args[0],
                               tlsf::SeedRelation::Sideways});
                break;
            case Expr::Op::Prev:
            case Expr::Op::Past:
                break;
            case Expr::Op::Binary:
                binary_root_edits(expr, polarity, out);
                if (expr.m_name == "=" || expr.m_name == "!=") {
                    // A comparison no literal covers, such as `a != b`.
                    out.push_back({"flip-literal",
                                   make_node(Expr::Op::Binary, expr.m_args,
                                             expr.m_name == "=" ? "!=" : "="),
                                   tlsf::SeedRelation::Sideways});
                }
                if (expr.m_name == "->") {
                    polarities[0] = flip(polarity);
                } else if (expr.m_name != "&" && expr.m_name != "|") {
                    polarities.assign(polarities.size(),
                                      Polarity::Indeterminate);
                }
                break;
            case Expr::Op::Call:
            case Expr::Op::Neg:
                polarities.assign(polarities.size(), Polarity::Indeterminate);
                break;
            case Expr::Op::Id:
                // A non-Boolean variable, as in `a != b` or a predicate's
                // argument.
                for (const VarInfo* var : swap_targets(
                         scalar(expr.m_name),
                         under_next ? pools.m_swaps_next : pools.m_swaps)) {
                    out.push_back({"swap-signal", make_id(var->m_name),
                                   tlsf::SeedRelation::Sideways});
                }
                return;
            default:
                // Constants, array cells and quantifiers.
                return;
        }
        for (std::size_t i = 0; i < expr.m_args.size(); ++i) {
            std::vector<Variant> inner;
            edits_of(expr.m_args[i], polarities[i], pools,
                     under_next || expr.m_op == Expr::Op::Next, inner);
            for (Variant& variant : inner) {
                variant.m_expr = with_arg(expr, i, std::move(variant.m_expr));
                out.push_back(std::move(variant));
            }
        }
    }
};

}  // namespace

std::string print_expr(const Expr& expr) {
    const auto arg = [&expr](std::size_t index) {
        return print_expr(*expr.m_args[index]);
    };
    switch (expr.m_op) {
        case Expr::Op::Num:
            return std::to_string(expr.m_num);
        case Expr::Op::Bool:
            return expr.m_bool ? "true" : "false";
        case Expr::Op::Id:
            return expr.m_name;
        case Expr::Op::Index:
            return arg(0) + "[" + arg(1) + "]";
        case Expr::Op::Call: {
            std::string out = expr.m_name + "(";
            for (std::size_t i = 0; i < expr.m_args.size(); ++i) {
                out += (i == 0 ? "" : ", ") + arg(i);
            }
            return out + ")";
        }
        case Expr::Op::Not:
            return "!" + arg(0);
        case Expr::Op::Neg:
            // Parenthesised, so that two minus signs never meet as `--`, a
            // comment.
            return "(-" + arg(0) + ")";
        case Expr::Op::Next:
            return "next(" + arg(0) + ")";
        case Expr::Op::Prev:
            return "PREV(" + arg(0) + ")";
        case Expr::Op::Binary:
            return "(" + arg(0) + " " + expr.m_name + " " + arg(1) + ")";
        case Expr::Op::Past:
            if (expr.m_args.size() == 2) {
                return "(" + arg(0) + " " + expr.m_name + " " + arg(1) + ")";
            }
            return expr.m_name + "(" + arg(0) + ")";
        case Expr::Op::Quantifier:
            return "(" + expr.m_name + " " + expr.m_var + " in " +
                   print_type(*expr.m_type) + ". " + arg(0) + ")";
    }
    return {};
}

std::string print_body(const KindedExpr& body) {
    std::string text = print_expr(*body.m_expr);
    if (starts_with_kind_word(text)) {
        text = "(" + text + ")";
    }
    switch (body.m_kind) {
        case ConstraintKind::Safety:
            return "G " + text;
        case ConstraintKind::Justice:
            return "GF " + text;
        default:
            return text;
    }
}

bool is_gr1(const KindedExpr& body) {
    return next_depth(*body.m_expr) <=
           (body.m_kind == ConstraintKind::Safety ? 1U : 0U);
}

std::vector<AstEdit> guarantee_ast_edits(const File& file,
                                         std::size_t constraint) {
    assert(!file.m_constraints.at(constraint).m_assumption);
    return Seeder(file).edits(constraint);
}

std::vector<AstEdit> assumption_ast_edits(const File& file,
                                          std::size_t constraint) {
    assert(file.m_constraints.at(constraint).m_assumption);
    return Seeder(file).edits(constraint);
}

// Names are matched as written, not resolved through scopes: a quantifier
// variable or a parameter named as a system variable counts as one, and a
// define or predicate is not looked into. Both sides of an edit are read
// the same way, and no edit adds a quantifier, a call or a define, so the
// comparison in Seeder::edits holds on every file the reader accepts.
std::set<std::string> forbidden_assumption_reads(const File& file,
                                                 const KindedExpr& body) {
    std::set<std::string> system;
    for (const VarDecl& var : file.m_vars) {
        if (var.m_kind == "sys" || var.m_kind == "aux") {
            system.insert(var.m_name);
        }
    }
    const bool initial = body.m_kind == ConstraintKind::Ini;
    std::set<std::string> out;
    const auto walk = [&system, &out, initial](const auto& self,
                                               const Expr& expr,
                                               bool under_next) -> void {
        if (expr.m_op == Expr::Op::Id && system.count(expr.m_name) != 0 &&
            (initial || under_next)) {
            out.insert(expr.m_name);
        }
        const bool next = under_next || expr.m_op == Expr::Op::Next;
        for (const ExprPtr& arg : expr.m_args) {
            self(self, *arg, next);
        }
    };
    walk(walk, *body.m_expr, false);
    return out;
}

bool adds_no_forbidden_read(const File& file, const KindedExpr& before,
                            const KindedExpr& after) {
    const std::set<std::string> had = forbidden_assumption_reads(file, before);
    const std::set<std::string> has = forbidden_assumption_reads(file, after);
    return std::includes(had.begin(), had.end(), has.begin(), has.end());
}

File apply_ast_edit(File file, const AstEdit& edit) {
    assert(edit.m_constraint < file.m_constraints.size());
    if (edit.m_drop) {
        file.m_constraints.erase(
            file.m_constraints.begin() +
            static_cast<std::ptrdiff_t>(edit.m_constraint));
    } else {
        file.m_constraints[edit.m_constraint].m_body = edit.m_body;
    }
    return file;
}

}  // namespace internal

namespace {

using internal::AstEdit;
using internal::Constraint;
using internal::File;

// The positions in File::m_constraints of the guarantees, or of the
// assumptions.
std::vector<std::size_t> positions(const File& file, bool assumptions) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < file.m_constraints.size(); ++i) {
        if (file.m_constraints[i].m_assumption == assumptions) {
            out.push_back(i);
        }
    }
    return out;
}

SeededEdit to_public(const File& file, std::size_t slot, const AstEdit& edit) {
    const Constraint& constraint = file.m_constraints[edit.m_constraint];
    SeededEdit out;
    out.m_drop = edit.m_drop;
    out.m_assumption = constraint.m_assumption;
    out.m_slot = slot;
    out.m_name = constraint.m_name;
    out.m_edit = edit.m_edit;
    out.m_before = internal::print_body(constraint.m_body);
    if (!edit.m_drop) {
        out.m_after = internal::print_body(edit.m_body);
    }
    out.m_relation = edit.m_relation;
    return out;
}

SeededEdit drop_of(const File& file, std::size_t slot, std::size_t constraint) {
    AstEdit drop;
    drop.m_constraint = constraint;
    drop.m_edit = "drop-assumption";
    drop.m_drop = true;
    drop.m_relation = tlsf::SeedRelation::Stronger;
    return to_public(file, slot, drop);
}

std::vector<SeededEdit> drops_of(const File& file) {
    std::vector<SeededEdit> out;
    const std::vector<std::size_t> assumptions = positions(file, true);
    out.reserve(assumptions.size());
    for (std::size_t slot = 0; slot < assumptions.size(); ++slot) {
        out.push_back(drop_of(file, slot, assumptions[slot]));
    }
    return out;
}

}  // namespace

std::vector<SeededEdit> seeded_edits(const std::string& text) {
    const File file = internal::parse_file(text);
    internal::Seeder seeder(file);
    std::vector<SeededEdit> out;
    const std::vector<std::size_t> guarantees = positions(file, false);
    for (std::size_t slot = 0; slot < guarantees.size(); ++slot) {
        for (const AstEdit& edit : seeder.edits(guarantees[slot])) {
            out.push_back(to_public(file, slot, edit));
        }
    }
    for (SeededEdit& drop : drops_of(file)) {
        out.push_back(std::move(drop));
    }
    return out;
}

std::size_t guarantee_count(const std::string& text) {
    return positions(internal::parse_file(text), false).size();
}

std::vector<SeededEdit> guarantee_edits(const std::string& text,
                                        std::size_t slot) {
    const File file = internal::parse_file(text);
    std::vector<SeededEdit> out;
    for (const AstEdit& edit :
         internal::guarantee_ast_edits(file, positions(file, false).at(slot))) {
        out.push_back(to_public(file, slot, edit));
    }
    return out;
}

std::vector<SeededEdit> assumption_drops(const std::string& text) {
    return drops_of(internal::parse_file(text));
}

std::size_t assumption_count(const std::string& text) {
    return positions(internal::parse_file(text), true).size();
}

std::vector<SeededEdit> assumption_edits(const std::string& text,
                                         std::size_t slot) {
    const File file = internal::parse_file(text);
    const std::size_t constraint = positions(file, true).at(slot);
    std::vector<SeededEdit> out;
    for (const AstEdit& edit :
         internal::assumption_ast_edits(file, constraint)) {
        out.push_back(to_public(file, slot, edit));
    }
    out.push_back(drop_of(file, slot, constraint));
    return out;
}

std::string apply_seeded_edit(const std::string& text, const SeededEdit& edit) {
    const File file = internal::parse_file(text);
    const std::vector<std::size_t> slots =
        positions(file, edit.m_assumption || edit.m_drop);
    if (edit.m_slot >= slots.size()) {
        throw std::invalid_argument("no constraint " +
                                    std::to_string(edit.m_slot) + " to edit");
    }
    const Constraint& constraint = file.m_constraints[slots[edit.m_slot]];
    if (internal::print_body(constraint.m_body) != edit.m_before) {
        throw std::invalid_argument("constraint " +
                                    std::to_string(edit.m_slot) +
                                    " is not the one the edit was made from");
    }
    if (edit.m_drop) {
        return text.substr(0, constraint.m_begin) +
               text.substr(constraint.m_end);
    }
    return text.substr(0, constraint.m_body_begin) + edit.m_after + ";" +
           text.substr(constraint.m_end);
}

}  // namespace spectra
