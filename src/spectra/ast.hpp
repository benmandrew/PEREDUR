#pragma once

// The parsed form of a Spectra file: expressions, types and declarations, as
// src/spectra/parser.cpp builds them and src/spectra/lowering.cpp reads them.
// Private to src/spectra.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace spectra::internal {

struct TypeExpr;
struct Expr;
using ExprPtr = std::shared_ptr<const Expr>;

/// An expression node. Which fields a node uses depends on its op.
struct Expr {
    enum class Op : std::uint8_t {
        Num,         ///< m_num
        Bool,        ///< m_bool
        Id,          ///< m_name
        Index,       ///< m_args = {base, index}
        Call,        ///< m_name(m_args...)
        Not,         ///< ! m_args[0]
        Neg,         ///< - m_args[0]
        Next,        ///< next(m_args[0])
        Prev,        ///< PREV m_args[0]
        Binary,      ///< m_args[0] m_name m_args[1]
        Past,        ///< m_name over m_args: SINCE/TRIGGERED two, ONCE/
                     ///< HISTORICALLY one
        Quantifier,  ///< m_name (forall/exists) m_var in m_type . m_args[0]
    };
    Op m_op = Op::Num;
    std::int64_t m_num = 0;
    bool m_bool = false;
    std::string m_name;
    std::vector<ExprPtr> m_args;
    std::string m_var;
    std::shared_ptr<const TypeExpr> m_type;
};

/// A type as written: boolean, Int(lo..hi), an enumeration or an alias, with
/// array dimensions. Bounds and dimensions are expressions, which may name
/// integer defines.
struct TypeExpr {
    enum class Kind : std::uint8_t { Bool, Int, Enum, Alias };
    Kind m_kind = Kind::Bool;
    ExprPtr m_lo;
    ExprPtr m_hi;
    std::vector<std::string> m_values;
    std::string m_alias;
    std::vector<ExprPtr> m_dims;
};

/// How a constraint holds: initially, always, or always eventually.
enum class ConstraintKind : std::uint8_t { Ini, Safety, Justice };

struct KindedExpr {
    ConstraintKind m_kind = ConstraintKind::Ini;
    ExprPtr m_expr;
};

struct Constraint {
    bool m_assumption = false;
    std::string m_name;
    KindedExpr m_body;
    /// Source offsets: the keyword, the body (its kind word or expression),
    /// and one past the closing `;`.
    std::size_t m_begin = 0;
    std::size_t m_body_begin = 0;
    std::size_t m_end = 0;
};

struct VarDecl {
    std::string m_kind;  // env, sys, aux or monitor
    std::string m_name;
    TypeExpr m_type;
};

struct Predicate {
    std::vector<std::string> m_params;
    ExprPtr m_body;
};

struct Monitor {
    std::string m_name;
    TypeExpr m_type;
    std::vector<KindedExpr> m_constraints;
};

struct Pattern {
    std::string m_name;
    std::vector<std::string> m_params;
    std::vector<std::pair<std::string, TypeExpr>> m_vars;
    std::vector<KindedExpr> m_constraints;
};

struct File {
    std::string m_name;
    std::vector<std::string> m_imports;
    std::vector<std::pair<std::string, TypeExpr>> m_types;
    std::vector<VarDecl> m_vars;
    std::vector<std::pair<std::string, ExprPtr>> m_defines;
    std::vector<std::pair<std::string, Predicate>> m_predicates;
    std::vector<Monitor> m_monitors;
    std::vector<Constraint> m_constraints;
    std::vector<Pattern> m_patterns;
};

/// Parses Spectra source text.
/// @throws std::invalid_argument on text it cannot read, and
///         spectra::Unsupported on a construct the reader does not lower.
File parse_file(const std::string& text);

/// Whether two declared patterns are the same up to the names of their
/// parameters and variables, which are compared by position.
bool same_pattern_shape(const Pattern& lhs, const Pattern& rhs);

}  // namespace spectra::internal
