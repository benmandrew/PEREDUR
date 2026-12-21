#pragma once

// Evaluates parsed Spectra expressions to formulae over bit-blasted atoms, as
// the Python importer's Lowering class does. Private to src/spectra.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/formulas.hpp"

namespace spectra::internal {

/// An enumeration value. A value of a declared type carries its position in
/// the type, which orders the values as Spectra does; a bare literal takes the
/// position of the value it is compared with.
struct EnumLit {
    std::string m_name;
    std::optional<int> m_ordinal;
};

/// The value one case of a Cases stands for.
using CaseKey = std::variant<std::int64_t, EnumLit>;

bool same_key(const CaseKey& lhs, const CaseKey& rhs);

/// A value as disjoint cases, one formula per value it can take, in the order
/// they were made.
struct Cases {
    std::vector<std::pair<CaseKey, Fid>> m_items;
    [[nodiscard]] const Fid* find(const CaseKey& key) const;
    void add(const CaseKey& key, Fid formula);
};

/// A bounded integer: m_off plus the unsigned code in m_bits (least
/// significant first), where each code at or above m_n-1 stands for m_n-1.
struct BitVector {
    std::vector<Fid> m_bits;
    std::int64_t m_off = 0;
    std::int64_t m_n = 0;
};

struct VarInfo;

/// A multi-dimensional array, indexed one dimension at a time.
struct ArrayRef {
    const VarInfo* m_var = nullptr;
    std::vector<std::size_t> m_prefix;
    int m_step = 0;
};

struct Value;

/// A one-dimensional array's cells.
struct ArrayList {
    std::vector<Value> m_cells;
};

/// What an expression evaluates to: a Boolean formula, an integer constant,
/// an enumeration literal, cases, a bit vector or an array.
struct Value {
    std::variant<Fid, std::int64_t, EnumLit, Cases, BitVector, ArrayList,
                 ArrayRef>
        m_value;
};

struct Env;

/// A name bound in an expression: a predicate argument, evaluated lazily in
/// its caller's environment so that `next` inside the predicate shifts it, or
/// a quantified variable's value.
struct Binding {
    const Expr* m_expr = nullptr;
    std::shared_ptr<const Env> m_env;
    std::optional<Value> m_constant;
};

struct Env {
    std::map<std::string, Binding> m_names;
};

/// A resolved type: no alias, bounds and dimensions evaluated.
struct ResolvedType {
    TypeExpr::Kind m_kind = TypeExpr::Kind::Bool;
    std::int64_t m_lo = 0;
    std::int64_t m_hi = 0;
    std::vector<std::string> m_values;
    std::vector<std::size_t> m_dims;
};

struct VarInfo {
    std::string m_kind;
    std::string m_name;
    ResolvedType m_type;
    /// Each cell's atoms, cells in lexicographic order of their indices: one
    /// atom for a Boolean cell, the code bits otherwise.
    std::vector<std::vector<std::string>> m_cells;
};

/// A local or library pattern the reader lowers to LTL, by its name in the
/// library table (see reader.cpp).
using PatternTable = std::map<std::string, std::string>;

class Lowering {
   public:
    explicit Lowering(const File& file);

    Formulas m_f;
    std::vector<VarInfo> m_vars;
    bool m_prev_underflow = false;
    bool m_prev_atoms_mode = false;
    /// Local pattern name -> the library pattern its body equals.
    PatternTable m_local_patterns;
    /// (a, b) at time 0 -> the atom of `Y(a SINCE b)`, in creation order.
    std::vector<std::tuple<Fid, Fid, std::string>> m_since_atoms;
    /// e at time 0 -> the atom of `PREV(e)`, in creation order.
    std::vector<std::pair<Fid, std::string>> m_prev_atoms;

    Value eval(const Expr& expr, int step, const Env& env);
    [[nodiscard]] static Fid boolean(const Value& value);
    std::string prev_atom(Fid at_zero);
    Fid prev_over_next(Fid at_zero, int step);
    [[nodiscard]] std::set<std::string> system_atoms() const;
    Value cell_value(const VarInfo& var, const std::vector<std::size_t>& index,
                     int step);
    /// The formula keeping every cell's code below its domain size, or
    /// nullopt when every code is a value. Every code decodes as a value, so
    /// this only narrows a system variable to one code per value.
    std::optional<Fid> domain_constraint(const VarInfo& var);
    [[nodiscard]] bool is_pattern(const std::string& name) const;
    Value select(const std::vector<Value>& cells, const Value& index);
    Value array_at(const ArrayRef& ref, const Value& index);

   private:
    const File& m_file;
    std::set<std::string> m_enum_values;
    std::map<std::tuple<std::string, int, bool>, std::pair<Value, bool>>
        m_define_cache;
    std::set<std::string> m_expanding;
    int m_call_depth = 0;

    void declare(const std::string& kind, const std::string& name,
                 const TypeExpr& declared,
                 std::map<std::string, std::string>& seen_atoms);
    ResolvedType resolve(const TypeExpr& type);
    std::int64_t constant(const ExprPtr& expr);
    [[nodiscard]] const VarInfo* find_var(const std::string& name) const;
    Value lookup(const std::string& name, int step, const Env& env);
    Value define_value(const std::string& name, const Expr& body, int step);
    Value call(const Expr& expr, int step, const Env& env);
    Value past(const Expr& expr, int step, const Env& env);
    Value quantifier(const Expr& expr, int step, const Env& env);
    Cases cases(const Value& value, bool limited);
    std::vector<Value> row_cells(const ArrayRef& ref);
    Value merge(std::vector<std::pair<Fid, Value>> picks);
    Fid compare(const std::string& oper, Value lhs, Value rhs);
    Value binary(const std::string& oper, const Value& lhs, const Value& rhs);
    Value arith(const std::string& oper, const Value& lhs, const Value& rhs);
};

}  // namespace spectra::internal
