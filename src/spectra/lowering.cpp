#include "spectra/lowering.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "spectra/reader.hpp"

namespace spectra::internal {

namespace {

// The most cases a value may be split into before the reader refuses it.
constexpr std::int64_t k_case_limit = 256;
// The largest integer domain and array the reader encodes, far above any
// SYNTECH file's, so that a code's width and a variable's atoms stay small.
constexpr std::int64_t k_max_domain = std::int64_t{1} << 20;
constexpr std::int64_t k_max_cells = 4096;
// How deep predicate calls may nest, which only a recursive predicate exceeds.
constexpr int k_max_call_depth = 64;

const std::array<std::array<const char*, 2>, 4> k_prefixes = {
    {{"env", "e_"}, {"sys", "s_"}, {"aux", "a_"}, {"monitor", "m_"}}};

std::string prefix_of(const std::string& kind) {
    for (const auto& row : k_prefixes) {
        if (kind == row[0]) {
            return row[1];
        }
    }
    throw std::invalid_argument("unknown variable kind " + kind);
}

// camelCase to snake_case: an underscore before each uppercase letter that
// follows a lowercase letter or a digit, then lowercase.
std::string snake(const std::string& name) {
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto chr = static_cast<unsigned char>(name[i]);
        if (i > 0 && std::isupper(chr) != 0) {
            const auto prev = static_cast<unsigned char>(name[i - 1]);
            if (std::islower(prev) != 0 || std::isdigit(prev) != 0) {
                out.push_back('_');
            }
        }
        out.push_back(static_cast<char>(std::tolower(chr)));
    }
    return out;
}

std::vector<std::vector<std::size_t>> cell_indices(
    const std::vector<std::size_t>& dims) {
    std::vector<std::vector<std::size_t>> out{{}};
    for (const std::size_t dim : dims) {
        std::vector<std::vector<std::size_t>> next;
        for (const auto& prefix : out) {
            for (std::size_t i = 0; i < dim; ++i) {
                std::vector<std::size_t> cell = prefix;
                cell.push_back(i);
                next.push_back(std::move(cell));
            }
        }
        out = std::move(next);
    }
    return out;
}

std::size_t flat_index(const std::vector<std::size_t>& dims,
                       const std::vector<std::size_t>& index) {
    std::size_t out = 0;
    for (std::size_t i = 0; i < dims.size(); ++i) {
        out = (out * dims[i]) + index[i];
    }
    return out;
}

std::int64_t domain_size(const ResolvedType& type) {
    if (type.m_kind == TypeExpr::Kind::Enum) {
        return static_cast<std::int64_t>(type.m_values.size());
    }
    return type.m_hi - type.m_lo + 1;
}

std::size_t bit_width(std::int64_t size) {
    std::size_t bits = 1;
    while ((std::int64_t{1} << bits) < size) {
        ++bits;
    }
    return bits;
}

// The code in @p bits equals @p code.
Fid code_eq(Formulas& formulas, const std::vector<Fid>& bits,
            std::int64_t code) {
    if (code < 0 || code >= (std::int64_t{1} << bits.size())) {
        return formulas.bottom();
    }
    std::vector<Fid> parts;
    parts.reserve(bits.size());
    for (std::size_t j = 0; j < bits.size(); ++j) {
        parts.push_back(((code >> j) & 1) != 0 ? bits[j]
                                               : formulas.neg(bits[j]));
    }
    return formulas.conj(parts);
}

// The code in @p bits is below @p bound, compared from the top bit down.
Fid code_lt(Formulas& formulas, const std::vector<Fid>& bits,
            std::int64_t bound) {
    if (bound <= 0) {
        return formulas.bottom();
    }
    if (bound >= (std::int64_t{1} << bits.size())) {
        return formulas.top();
    }
    Fid out = formulas.bottom();
    for (std::size_t j = 0; j < bits.size(); ++j) {
        // out: the code's low j bits are below bound's low j bits.
        out = ((bound >> j) & 1) != 0
                  ? formulas.disj({formulas.neg(bits[j]), out})
                  : formulas.conj({formulas.neg(bits[j]), out});
    }
    return out;
}

std::string flip(const std::string& oper) {
    if (oper == "<") {
        return ">";
    }
    if (oper == "<=") {
        return ">=";
    }
    if (oper == ">") {
        return "<";
    }
    if (oper == ">=") {
        return "<=";
    }
    return oper;
}

bool is_test(const std::string& oper) {
    return oper == "=" || oper == "!=" || oper == "<" || oper == "<=" ||
           oper == ">" || oper == ">=";
}

// Codes at or above a domain's last value all decode as that value, so every
// bit pattern names a value and no domain constraint is needed. Each code
// below the last names the value at its index, as before.

// The decoded value of a code in @p bits, over a domain of @p size values,
// equals the value at index @p value.
Fid value_eq(Formulas& formulas, const std::vector<Fid>& bits,
             std::int64_t size, std::int64_t value) {
    if (value < 0 || value >= size) {
        return formulas.bottom();
    }
    if (value == size - 1 && size < (std::int64_t{1} << bits.size())) {
        return formulas.neg(code_lt(formulas, bits, value));
    }
    return code_eq(formulas, bits, value);
}

// The decoded value is below index @p bound. Decoding is monotone and keeps
// every code below the last value, so this is the code's own comparison.
Fid value_lt(Formulas& formulas, const std::vector<Fid>& bits,
             std::int64_t size, std::int64_t bound) {
    if (bound >= size) {
        return formulas.top();
    }
    return code_lt(formulas, bits, bound);
}

// @p bits op @p value over the decoded value of a domain of @p size values,
// op one of =, !=, <, <=, >, >=.
Fid value_compare(Formulas& formulas, const std::string& oper,
                  const std::vector<Fid>& bits, std::int64_t size,
                  std::int64_t value) {
    if (oper == "=") {
        return value_eq(formulas, bits, size, value);
    }
    if (oper == "!=") {
        return formulas.neg(value_eq(formulas, bits, size, value));
    }
    if (oper == "<") {
        return value_lt(formulas, bits, size, value);
    }
    if (oper == "<=") {
        return value_lt(formulas, bits, size, value + 1);
    }
    if (oper == ">") {
        return formulas.neg(value_lt(formulas, bits, size, value + 1));
    }
    return formulas.neg(value_lt(formulas, bits, size, value));
}

// @p bit_vec op @p value, value an integer.
Fid const_compare(Formulas& formulas, const std::string& oper,
                  const BitVector& bit_vec, const CaseKey& value) {
    if (!std::holds_alternative<std::int64_t>(value)) {
        throw std::invalid_argument(
            "an integer compared with an enumeration value");
    }
    return value_compare(formulas, oper, bit_vec.m_bits, bit_vec.m_n,
                         std::get<std::int64_t>(value) - bit_vec.m_off);
}

// @p lhs op @p rhs for two codes, padded with false to one width. The codes
// are compared as they stand, so both must name their values directly.
Fid bv_compare(Formulas& formulas, std::string oper, std::vector<Fid> lhs,
               std::vector<Fid> rhs) {
    const std::size_t width = std::max(lhs.size(), rhs.size());
    lhs.resize(width, formulas.bottom());
    rhs.resize(width, formulas.bottom());
    if (oper == "=" || oper == "!=") {
        std::vector<Fid> parts;
        parts.reserve(width);
        for (std::size_t i = 0; i < width; ++i) {
            parts.push_back(formulas.iff(lhs[i], rhs[i]));
        }
        const Fid equal = formulas.conj(parts);
        return oper == "=" ? equal : formulas.neg(equal);
    }
    if (oper == ">" || oper == ">=") {
        std::swap(lhs, rhs);
        oper = flip(oper);
    }
    Fid out = oper == "<" ? formulas.bottom() : formulas.top();
    for (std::size_t i = 0; i < width; ++i) {
        // out: lhs's low bits are below (or at most) rhs's low bits.
        out =
            formulas.disj({formulas.conj({formulas.neg(lhs[i]), rhs[i]}),
                           formulas.conj({formulas.iff(lhs[i], rhs[i]), out})});
    }
    return out;
}

// Whether some code of @p bit_vec decodes as its last value without naming
// it, which happens when the domain size is not a power of two.
bool aliases(const BitVector& bit_vec) {
    return bit_vec.m_n < (std::int64_t{1} << bit_vec.m_bits.size());
}

// One way a decoded value can arise: under m_guard it is the code in m_bits,
// every code then below m_size, or else the constant m_value.
struct Branch {
    Fid m_guard;
    std::vector<Fid> m_bits;
    std::int64_t m_size = 0;
    std::int64_t m_value = 0;
};

std::vector<Branch> branches(Formulas& formulas, const BitVector& bit_vec) {
    if (!aliases(bit_vec)) {
        return {Branch{formulas.top(), bit_vec.m_bits, bit_vec.m_n, 0}};
    }
    const std::int64_t last = bit_vec.m_n - 1;
    const Fid below = code_lt(formulas, bit_vec.m_bits, last);
    return {Branch{below, bit_vec.m_bits, last, 0},
            Branch{formulas.neg(below), {}, 0, last}};
}

// @p lhs op @p rhs, op one of =, !=, < and <=, for two constants.
bool const_holds(const std::string& oper, std::int64_t lhs, std::int64_t rhs) {
    if (oper == "=") {
        return lhs == rhs;
    }
    if (oper == "!=") {
        return lhs != rhs;
    }
    if (oper == "<") {
        return lhs < rhs;
    }
    return lhs <= rhs;
}

// @p left op @p right for one branch of each side, op one of =, !=, < and
// <=.
Fid branch_compare(Formulas& formulas, const std::string& oper,
                   const Branch& left, const Branch& right) {
    if (!left.m_bits.empty() && !right.m_bits.empty()) {
        return bv_compare(formulas, oper, left.m_bits, right.m_bits);
    }
    if (!left.m_bits.empty()) {
        return value_compare(formulas, oper, left.m_bits, left.m_size,
                             right.m_value);
    }
    if (!right.m_bits.empty()) {
        return value_compare(formulas, flip(oper), right.m_bits, right.m_size,
                             left.m_value);
    }
    return const_holds(oper, left.m_value, right.m_value) ? formulas.top()
                                                          : formulas.bottom();
}

// @p lhs op @p rhs, op one of =, !=, < and <=, for two codes of one domain
// size whose last value L both alias. Equal codes decode equal, and two codes
// at L or above decode equal. min(x, L) < min(y, L) exactly when x < y and
// x < L.
Fid same_size_compare(Formulas& formulas, const std::string& oper,
                      const BitVector& lhs, const BitVector& rhs) {
    const std::int64_t last = lhs.m_n - 1;
    const Fid lhs_below = code_lt(formulas, lhs.m_bits, last);
    const Fid rhs_below = code_lt(formulas, rhs.m_bits, last);
    if (oper == "=" || oper == "!=") {
        const Fid equal =
            formulas.disj({bv_compare(formulas, "=", lhs.m_bits, rhs.m_bits),
                           formulas.conj({formulas.neg(lhs_below),
                                          formulas.neg(rhs_below)})});
        return oper == "=" ? equal : formulas.neg(equal);
    }
    if (oper == "<") {
        return formulas.conj(
            {lhs_below, bv_compare(formulas, "<", lhs.m_bits, rhs.m_bits)});
    }
    return formulas.neg(formulas.conj(
        {rhs_below, bv_compare(formulas, "<", rhs.m_bits, lhs.m_bits)}));
}

// @p lhs op @p rhs over decoded values, the two sharing an offset. Raw codes
// compare directly only where neither side aliases.
Fid decoded_compare(Formulas& formulas, std::string oper, BitVector lhs,
                    BitVector rhs) {
    if (!aliases(lhs) && !aliases(rhs)) {
        return bv_compare(formulas, oper, lhs.m_bits, rhs.m_bits);
    }
    if (oper == ">" || oper == ">=") {
        std::swap(lhs, rhs);
        oper = flip(oper);
    }
    if (lhs.m_n == rhs.m_n) {
        return same_size_compare(formulas, oper, lhs, rhs);
    }
    std::vector<Fid> parts;
    for (const Branch& left : branches(formulas, lhs)) {
        for (const Branch& right : branches(formulas, rhs)) {
            parts.push_back(
                formulas.conj({left.m_guard, right.m_guard,
                               branch_compare(formulas, oper, left, right)}));
        }
    }
    return formulas.disj(parts);
}

std::int64_t floor_div(std::int64_t lhs, std::int64_t rhs) {
    const std::int64_t quot = lhs / rhs;
    return (lhs % rhs != 0 && ((lhs < 0) != (rhs < 0))) ? quot - 1 : quot;
}

// Integer arithmetic as Python does it (floor division and modulo); nullopt
// for a division by zero.
std::optional<std::int64_t> int_op(const std::string& oper,
                                   const CaseKey& lhs_key,
                                   const CaseKey& rhs_key) {
    if (!std::holds_alternative<std::int64_t>(lhs_key) ||
        !std::holds_alternative<std::int64_t>(rhs_key)) {
        throw std::invalid_argument("arithmetic on an enumeration value");
    }
    const std::int64_t lhs = std::get<std::int64_t>(lhs_key);
    const std::int64_t rhs = std::get<std::int64_t>(rhs_key);
    std::int64_t out = 0;
    bool overflow = false;
    if (oper == "+") {
        overflow = __builtin_add_overflow(lhs, rhs, &out);
    } else if (oper == "-") {
        overflow = __builtin_sub_overflow(lhs, rhs, &out);
    } else if (oper == "*") {
        overflow = __builtin_mul_overflow(lhs, rhs, &out);
    }
    if (overflow) {
        throw std::invalid_argument("integer overflow");
    }
    if (oper == "+" || oper == "-" || oper == "*") {
        return out;
    }
    if (oper == "/" || oper == "mod") {
        if (rhs == 0) {
            return std::nullopt;
        }
        if (rhs == -1 && lhs == std::numeric_limits<std::int64_t>::min()) {
            throw std::invalid_argument("integer overflow");
        }
        const std::int64_t quot = floor_div(lhs, rhs);
        return oper == "/" ? quot : lhs - (quot * rhs);
    }
    throw std::invalid_argument("unknown operator " + oper);
}

bool test(const std::string& oper, const CaseKey& lhs, const CaseKey& rhs) {
    if (oper == "=") {
        return same_key(lhs, rhs);
    }
    if (oper == "!=") {
        return !same_key(lhs, rhs);
    }
    const std::int64_t left = std::get<std::int64_t>(lhs);
    const std::int64_t right = std::get<std::int64_t>(rhs);
    if (oper == "<") {
        return left < right;
    }
    if (oper == "<=") {
        return left <= right;
    }
    if (oper == ">") {
        return left > right;
    }
    return left >= right;
}

// Two enumeration case maps keyed by position in their type.
std::pair<Cases, Cases> enum_ordinals(const Cases& lhs, const Cases& rhs) {
    std::map<std::string, int> pos;
    for (const Cases* side : {&lhs, &rhs}) {
        for (const auto& [key, formula] : side->m_items) {
            if (!std::holds_alternative<EnumLit>(key)) {
                throw std::invalid_argument(
                    "an enumeration compared with an integer");
            }
            const auto& lit = std::get<EnumLit>(key);
            if (lit.m_ordinal.has_value()) {
                pos.emplace(lit.m_name, *lit.m_ordinal);
            }
        }
    }
    auto convert = [&pos](const Cases& side) {
        Cases out;
        for (const auto& [key, formula] : side.m_items) {
            const std::string& name = std::get<EnumLit>(key).m_name;
            const auto found = pos.find(name);
            if (found == pos.end()) {
                throw std::invalid_argument("no order for " + name);
            }
            out.add(std::int64_t{found->second}, formula);
        }
        return out;
    };
    return {convert(lhs), convert(rhs)};
}

// The atoms of the cell at @p index of a variable named @p base: one for a
// Boolean, the code bits otherwise.
std::vector<std::string> cell_atoms(const std::string& base, std::size_t nbits,
                                    const std::vector<std::size_t>& index) {
    std::string cell = base;
    for (const std::size_t dim_index : index) {
        cell += "__i" + std::to_string(dim_index);
    }
    std::vector<std::string> atoms;
    if (nbits == 0) {
        atoms.push_back(cell);
        return atoms;
    }
    atoms.reserve(nbits);
    for (std::size_t j = 0; j < nbits; ++j) {
        atoms.push_back(cell + "__b" + std::to_string(j));
    }
    return atoms;
}

// Records @p atoms as @p owner's, refusing an atom another variable has.
void claim_atoms(const std::vector<std::string>& atoms,
                 const std::string& owner,
                 std::map<std::string, std::string>& seen_atoms) {
    for (const std::string& atom : atoms) {
        const auto [found, inserted] = seen_atoms.emplace(atom, owner);
        if (!inserted) {
            std::string message = "atom ";
            message += atom;
            message += " names both ";
            message += found->second;
            message += " and ";
            message += owner;
            throw std::invalid_argument(message);
        }
    }
}

bool is_formula(const Value& value) {
    return std::holds_alternative<Fid>(value.m_value);
}

bool is_const(const Value& value) {
    return std::holds_alternative<std::int64_t>(value.m_value);
}

}  // namespace

bool same_key(const CaseKey& lhs, const CaseKey& rhs) {
    if (lhs.index() != rhs.index()) {
        return false;
    }
    if (std::holds_alternative<std::int64_t>(lhs)) {
        return std::get<std::int64_t>(lhs) == std::get<std::int64_t>(rhs);
    }
    return std::get<EnumLit>(lhs).m_name == std::get<EnumLit>(rhs).m_name;
}

const Fid* Cases::find(const CaseKey& key) const {
    for (const auto& [item_key, formula] : m_items) {
        if (same_key(item_key, key)) {
            return &formula;
        }
    }
    return nullptr;
}

void Cases::add(const CaseKey& key, Fid formula) {
    m_items.emplace_back(key, formula);
}

Lowering::Lowering(const File& file) : m_file(file) {
    for (const auto& [name, type] : file.m_types) {
        if (type.m_kind == TypeExpr::Kind::Enum) {
            m_enum_values.insert(type.m_values.begin(), type.m_values.end());
        }
    }
    std::map<std::string, std::string> seen_atoms;
    for (const VarDecl& var : file.m_vars) {
        declare(var.m_kind, var.m_name, var.m_type, seen_atoms);
    }
    for (const Monitor& monitor : file.m_monitors) {
        declare("monitor", monitor.m_name, monitor.m_type, seen_atoms);
    }
}

void Lowering::declare(const std::string& kind, const std::string& name,
                       const TypeExpr& declared,
                       std::map<std::string, std::string>& seen_atoms) {
    ResolvedType type = resolve(declared);
    if (type.m_kind == TypeExpr::Kind::Enum) {
        m_enum_values.insert(type.m_values.begin(), type.m_values.end());
    }
    if (find_var(name) != nullptr) {
        throw std::invalid_argument("variable " + name + " declared twice");
    }
    VarInfo var{kind, name, std::move(type), {}};
    const std::string base = prefix_of(kind) + snake(name);
    const std::size_t nbits = var.m_type.m_kind == TypeExpr::Kind::Bool
                                  ? 0
                                  : bit_width(domain_size(var.m_type));
    for (const auto& index : cell_indices(var.m_type.m_dims)) {
        std::vector<std::string> atoms = cell_atoms(base, nbits, index);
        claim_atoms(atoms, name, seen_atoms);
        var.m_cells.push_back(std::move(atoms));
    }
    m_vars.push_back(std::move(var));
}

ResolvedType Lowering::resolve(const TypeExpr& type) {
    std::vector<ExprPtr> dims;
    const TypeExpr* base = &type;
    std::set<std::string> seen;
    std::vector<const TypeExpr*> chain{base};
    while (base->m_kind == TypeExpr::Kind::Alias) {
        const auto found = std::find_if(
            m_file.m_types.begin(), m_file.m_types.end(),
            [base](const auto& entry) { return entry.first == base->m_alias; });
        if (found == m_file.m_types.end() ||
            !seen.insert(base->m_alias).second) {
            throw std::invalid_argument("unknown type " + base->m_alias);
        }
        base = &found->second;
        chain.push_back(base);
    }
    // The innermost type's dimensions come first.
    for (auto link = chain.rbegin(); link != chain.rend(); ++link) {
        dims.insert(dims.end(), (*link)->m_dims.begin(), (*link)->m_dims.end());
    }
    ResolvedType out;
    out.m_kind = base->m_kind;
    out.m_values = base->m_values;
    if (base->m_kind == TypeExpr::Kind::Int) {
        out.m_lo = constant(base->m_lo);
        out.m_hi = constant(base->m_hi);
        if (out.m_hi < out.m_lo) {
            throw std::invalid_argument("an empty integer range");
        }
        if (out.m_hi - out.m_lo >= k_max_domain || out.m_hi - out.m_lo < 0) {
            throw Unsupported("an integer range too large to encode");
        }
    }
    std::int64_t cells = 1;
    for (const ExprPtr& dim : dims) {
        const std::int64_t size = constant(dim);
        if (size <= 0) {
            throw std::invalid_argument("an array dimension below 1");
        }
        cells *= size;
        if (cells > k_max_cells) {
            throw Unsupported("an array too large to encode");
        }
        out.m_dims.push_back(static_cast<std::size_t>(size));
    }
    return out;
}

std::int64_t Lowering::constant(const ExprPtr& expr) {
    const Value value = eval(*expr, 0, Env{});
    if (!is_const(value)) {
        throw std::invalid_argument("a bound that is not an integer constant");
    }
    return std::get<std::int64_t>(value.m_value);
}

const VarInfo* Lowering::find_var(const std::string& name) const {
    for (const VarInfo& var : m_vars) {
        if (var.m_name == name) {
            return &var;
        }
    }
    return nullptr;
}

Value Lowering::cell_value(const VarInfo& var,
                           const std::vector<std::size_t>& index, int step) {
    const std::vector<std::string>& atoms =
        var.m_cells[flat_index(var.m_type.m_dims, index)];
    if (var.m_type.m_kind == TypeExpr::Kind::Bool) {
        return Value{m_f.atom(atoms[0], step)};
    }
    std::vector<Fid> bits;
    bits.reserve(atoms.size());
    for (const std::string& atom : atoms) {
        bits.push_back(m_f.atom(atom, step));
    }
    if (var.m_type.m_kind == TypeExpr::Kind::Enum) {
        Cases out;
        for (std::size_t code = 0; code < var.m_type.m_values.size(); ++code) {
            out.add(
                EnumLit{var.m_type.m_values[code], static_cast<int>(code)},
                value_eq(m_f, bits,
                         static_cast<std::int64_t>(var.m_type.m_values.size()),
                         static_cast<std::int64_t>(code)));
        }
        return Value{std::move(out)};
    }
    return Value{
        BitVector{std::move(bits), var.m_type.m_lo, domain_size(var.m_type)}};
}

std::optional<Fid> Lowering::domain_constraint(const VarInfo& var) {
    if (var.m_type.m_kind == TypeExpr::Kind::Bool) {
        return std::nullopt;
    }
    const std::int64_t size = domain_size(var.m_type);
    std::vector<Fid> parts;
    for (const std::vector<std::string>& atoms : var.m_cells) {
        if (size == (std::int64_t{1} << atoms.size())) {
            continue;
        }
        std::vector<Fid> bits;
        bits.reserve(atoms.size());
        for (const std::string& atom : atoms) {
            bits.push_back(m_f.atom(atom));
        }
        parts.push_back(code_lt(m_f, bits, size));
    }
    if (parts.empty()) {
        return std::nullopt;
    }
    return m_f.conj(parts);
}

Fid Lowering::boolean(const Value& value) {
    if (!is_formula(value)) {
        throw std::invalid_argument(
            "a value that is not Boolean where a Boolean is needed");
    }
    return std::get<Fid>(value.m_value);
}

Value Lowering::eval(const Expr& expr, int step, const Env& env) {
    switch (expr.m_op) {
        case Expr::Op::Num:
            return Value{expr.m_num};
        case Expr::Op::Bool:
            return Value{expr.m_bool ? m_f.top() : m_f.bottom()};
        case Expr::Op::Id:
            return lookup(expr.m_name, step, env);
        case Expr::Op::Index: {
            const Value base = eval(*expr.m_args[0], step, env);
            const Value index = eval(*expr.m_args[1], step, env);
            if (std::holds_alternative<ArrayRef>(base.m_value)) {
                return array_at(std::get<ArrayRef>(base.m_value), index);
            }
            if (!std::holds_alternative<ArrayList>(base.m_value)) {
                throw std::invalid_argument(
                    "indexing something that is not an array");
            }
            return select(std::get<ArrayList>(base.m_value).m_cells, index);
        }
        case Expr::Op::Call:
            return call(expr, step, env);
        case Expr::Op::Not:
            return Value{m_f.neg(boolean(eval(*expr.m_args[0], step, env)))};
        case Expr::Op::Neg:
            return arith("-", Value{std::int64_t{0}},
                         eval(*expr.m_args[0], step, env));
        case Expr::Op::Next:
            return eval(*expr.m_args[0], step + 1, env);
        case Expr::Op::Prev: {
            if (m_prev_atoms_mode) {
                const Fid at_zero = boolean(eval(*expr.m_args[0], 0, env));
                if (!m_f.is_temporal(at_zero)) {
                    return Value{m_f.atom(prev_atom(at_zero), step)};
                }
                return Value{prev_over_next(at_zero, step)};
            }
            if (step == 0) {
                m_prev_underflow = true;
                return Value{m_f.bottom()};
            }
            return Value{boolean(eval(*expr.m_args[0], step - 1, env))};
        }
        case Expr::Op::Past:
            return past(expr, step, env);
        case Expr::Op::Binary: {
            const Value lhs = eval(*expr.m_args[0], step, env);
            const Value rhs = eval(*expr.m_args[1], step, env);
            return binary(expr.m_name, lhs, rhs);
        }
        case Expr::Op::Quantifier:
            return quantifier(expr, step, env);
    }
    throw std::invalid_argument("cannot evaluate an expression");
}

// SINCE, TRIGGERED, ONCE and HISTORICALLY at @p step. `a SINCE b` holds when
// b holds now, or held at some past state and a has held at every state after
// it up to now (Spectra user guide); at time 0 it is b. With y a fresh atom
// for `PREV(a SINCE b)`, false at time 0 and `G(X y <-> (b | (a & y)))`, it is
// `b | (a & y)`, which reads the current state only. The others reduce to it:
// `ONCE b` is `true SINCE b`, `HISTORICALLY a` is `!ONCE !a`, and
// `a TRIGGERED b` is `!(!a SINCE !b)`, as in NuSMV.
Value Lowering::past(const Expr& expr, int step, const Env& env) {
    const std::string& oper = expr.m_name;
    const Expr* left = expr.m_args.size() == 2 ? expr.m_args[0].get() : nullptr;
    const Expr* right = expr.m_args.back().get();
    const bool negate = oper == "TRIGGERED" || oper == "HISTORICALLY";
    auto operand = [&](const Expr* side, int when) {
        if (side == nullptr) {
            return m_f.top();
        }
        const Fid value = boolean(eval(*side, when, env));
        return negate ? m_f.neg(value) : value;
    };
    const bool saved = m_prev_underflow;
    m_prev_underflow = false;
    const Fid a_zero = operand(left, 0);
    const Fid b_zero = operand(right, 0);
    if (m_prev_underflow || m_f.is_temporal(a_zero) ||
        m_f.is_temporal(b_zero)) {
        throw Unsupported(oper + " over next or PREV");
    }
    m_prev_underflow = saved;
    std::string name;
    for (const auto& [a_key, b_key, atom] : m_since_atoms) {
        if (a_key == a_zero && b_key == b_zero) {
            name = atom;
        }
    }
    if (name.empty()) {
        name = "p_since" + std::to_string(m_since_atoms.size());
        m_since_atoms.emplace_back(a_zero, b_zero, name);
    }
    const Fid now_b = operand(right, step);
    const Fid now_a = operand(left, step);
    const Fid out = m_f.disj({now_b, m_f.conj({now_a, m_f.atom(name, step)})});
    return Value{negate ? m_f.neg(out) : out};
}

// PREV(e), where e reads one step on, as PREV(true) & e', where e' reads each
// atom of e at step 1 now and each atom at step 0 through its own PREV input.
// On the first step PREV(true) is false, as PREV(e) is.
Fid Lowering::prev_over_next(Fid at_zero, int step) {
    const Fid pulled = m_f.substitute(
        at_zero, [this, step](const std::string& name, int offset) {
            if (offset > 1) {
                throw Unsupported("PREV over next(next)");
            }
            if (offset == 1) {
                return m_f.atom(name, step);
            }
            return m_f.atom(prev_atom(m_f.atom(name)), step);
        });
    return m_f.conj({m_f.atom(prev_atom(m_f.top()), step), pulled});
}

std::string Lowering::prev_atom(Fid at_zero) {
    if (m_f.is_temporal(at_zero)) {
        throw Unsupported("PREV over next");
    }
    for (const auto& [key, atom] : m_prev_atoms) {
        if (key == at_zero) {
            return atom;
        }
    }
    std::string name = "p_prev" + std::to_string(m_prev_atoms.size());
    m_prev_atoms.emplace_back(at_zero, name);
    return name;
}

std::set<std::string> Lowering::system_atoms() const {
    std::set<std::string> out;
    for (const VarInfo& var : m_vars) {
        if (var.m_kind == "env") {
            continue;
        }
        for (const auto& atoms : var.m_cells) {
            out.insert(atoms.begin(), atoms.end());
        }
    }
    return out;
}

Value Lowering::define_value(const std::string& name, const Expr& body,
                             int step) {
    // The cache keeps whether the value read PREV at time 0, so that a define
    // reused from it still marks the underflow.
    const auto key = std::make_tuple(name, step, m_prev_atoms_mode);
    auto found = m_define_cache.find(key);
    if (found == m_define_cache.end()) {
        if (!m_expanding.insert(name).second) {
            throw std::invalid_argument("define " + name + " is recursive");
        }
        const bool saved = m_prev_underflow;
        m_prev_underflow = false;
        try {
            Value value = eval(body, step, Env{});
            found = m_define_cache
                        .emplace(key, std::make_pair(std::move(value),
                                                     m_prev_underflow))
                        .first;
        } catch (...) {
            m_expanding.erase(name);
            m_prev_underflow = saved;
            throw;
        }
        m_expanding.erase(name);
        m_prev_underflow = saved;
    }
    m_prev_underflow = m_prev_underflow || found->second.second;
    return found->second.first;
}

Value Lowering::lookup(const std::string& name, int step, const Env& env) {
    const auto bound = env.m_names.find(name);
    if (bound != env.m_names.end()) {
        if (bound->second.m_constant.has_value()) {
            return *bound->second.m_constant;
        }
        return eval(*bound->second.m_expr, step, *bound->second.m_env);
    }
    for (const auto& [define, body] : m_file.m_defines) {
        if (define == name) {
            return define_value(name, *body, step);
        }
    }
    if (const VarInfo* var = find_var(name)) {
        const std::vector<std::size_t>& dims = var->m_type.m_dims;
        if (dims.size() > 1) {
            return Value{ArrayRef{var, {}, step}};
        }
        if (dims.size() == 1) {
            ArrayList cells;
            for (std::size_t i = 0; i < dims[0]; ++i) {
                cells.m_cells.push_back(cell_value(*var, {i}, step));
            }
            return Value{std::move(cells)};
        }
        return cell_value(*var, {}, step);
    }
    if (m_enum_values.count(name) != 0) {
        return Value{EnumLit{name, std::nullopt}};
    }
    if (is_pattern(name)) {
        throw std::invalid_argument("pattern " + name +
                                    " inside an expression");
    }
    throw std::invalid_argument("unknown name " + name);
}

bool Lowering::is_pattern(const std::string& name) const {
    // The names in SYNTECH17/patterns/DwyerPatterns.spectra: five by meaning,
    // the rest `pattern<n>`.
    static const std::set<std::string> k_named = {
        "notP_globally", "notP_beforeR", "pBecomesTrue_betweenQandR",
        "pHolds_afterQuntilR", "pRespondsToS"};
    const std::string numbered = "pattern";
    const bool is_numbered =
        name.size() > numbered.size() &&
        name.compare(0, numbered.size(), numbered) == 0 &&
        std::all_of(name.begin() + static_cast<std::ptrdiff_t>(numbered.size()),
                    name.end(), [](char chr) {
                        return std::isdigit(static_cast<unsigned char>(chr)) !=
                               0;
                    });
    return m_local_patterns.count(name) != 0 || k_named.count(name) != 0 ||
           is_numbered;
}

std::vector<Value> Lowering::row_cells(const ArrayRef& ref) {
    const std::vector<std::size_t>& dims = ref.m_var->m_type.m_dims;
    const std::size_t size = dims[ref.m_prefix.size()];
    std::vector<Value> cells;
    for (std::size_t i = 0; i < size; ++i) {
        std::vector<std::size_t> prefix = ref.m_prefix;
        prefix.push_back(i);
        if (prefix.size() == dims.size()) {
            cells.push_back(cell_value(*ref.m_var, prefix, ref.m_step));
        } else {
            cells.push_back(Value{ArrayRef{ref.m_var, prefix, ref.m_step}});
        }
    }
    return cells;
}

Value Lowering::array_at(const ArrayRef& ref, const Value& index) {
    return select(row_cells(ref), index);
}

Value Lowering::select(const std::vector<Value>& cells, const Value& index) {
    if (is_const(index)) {
        const std::int64_t at_index = std::get<std::int64_t>(index.m_value);
        if (at_index < 0 ||
            at_index >= static_cast<std::int64_t>(cells.size())) {
            throw std::invalid_argument("index " + std::to_string(at_index) +
                                        " out of bounds");
        }
        return cells[static_cast<std::size_t>(at_index)];
    }
    const Cases by_index = cases(index, true);
    std::vector<std::pair<Fid, Value>> picks;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (const Fid* guard =
                by_index.find(CaseKey{static_cast<std::int64_t>(i)})) {
            picks.emplace_back(*guard, cells[i]);
        }
    }
    return merge(std::move(picks));
}

// The value that is each pick's value under its guard, the guards disjoint.
// Rows of one array merge cell by cell, so `a[i][0]` is `a[i]`'s cell 0.
Value Lowering::merge(std::vector<std::pair<Fid, Value>> picks) {
    const bool all_rows =
        !picks.empty() &&
        std::all_of(picks.begin(), picks.end(), [](const auto& pick) {
            return std::holds_alternative<ArrayRef>(pick.second.m_value);
        });
    if (all_rows) {
        std::vector<std::vector<Value>> rows;
        rows.reserve(picks.size());
        for (const auto& pick : picks) {
            rows.push_back(row_cells(std::get<ArrayRef>(pick.second.m_value)));
        }
        ArrayList out;
        for (std::size_t col = 0; col < rows.front().size(); ++col) {
            std::vector<std::pair<Fid, Value>> column;
            column.reserve(picks.size());
            for (std::size_t row = 0; row < picks.size(); ++row) {
                column.emplace_back(picks[row].first, rows[row][col]);
            }
            out.m_cells.push_back(merge(std::move(column)));
        }
        return Value{std::move(out)};
    }
    const bool any_bv =
        std::any_of(picks.begin(), picks.end(), [](const auto& pick) {
            return std::holds_alternative<BitVector>(pick.second.m_value);
        });
    if (any_bv) {
        for (auto& pick : picks) {
            pick.second = Value{cases(pick.second, true)};
        }
    }
    const bool all_formulae =
        std::all_of(picks.begin(), picks.end(),
                    [](const auto& pick) { return is_formula(pick.second); });
    if (all_formulae) {
        std::vector<Fid> parts;
        parts.reserve(picks.size());
        for (const auto& [guard, cell] : picks) {
            parts.push_back(m_f.conj({guard, std::get<Fid>(cell.m_value)}));
        }
        return Value{m_f.disj(parts)};
    }
    const bool all_cases =
        std::all_of(picks.begin(), picks.end(), [](const auto& pick) {
            return std::holds_alternative<Cases>(pick.second.m_value);
        });
    if (!all_cases) {
        throw std::invalid_argument(
            "cells of mixed kinds indexed by a variable");
    }
    std::vector<std::pair<CaseKey, std::vector<Fid>>> groups;
    for (const auto& [guard, cell] : picks) {
        for (const auto& item : std::get<Cases>(cell.m_value).m_items) {
            const CaseKey& key = item.first;
            const Fid formula = item.second;
            auto group = std::find_if(groups.begin(), groups.end(),
                                      [&key](const auto& entry) {
                                          return same_key(entry.first, key);
                                      });
            if (group == groups.end()) {
                groups.emplace_back(key, std::vector<Fid>{});
                group = std::prev(groups.end());
            }
            group->second.push_back(m_f.conj({guard, formula}));
        }
    }
    Cases out;
    for (const auto& [key, parts] : groups) {
        out.add(key, m_f.disj(parts));
    }
    return Value{std::move(out)};
}

Value Lowering::call(const Expr& expr, int step, const Env& env) {
    const std::string& name = expr.m_name;
    const auto found = std::find_if(
        m_file.m_predicates.begin(), m_file.m_predicates.end(),
        [&name](const auto& entry) { return entry.first == name; });
    if (found == m_file.m_predicates.end()) {
        if (is_pattern(name)) {
            throw std::invalid_argument("pattern " + name +
                                        " inside an expression");
        }
        throw std::invalid_argument("unknown predicate " + name);
    }
    const Predicate& predicate = found->second;
    if (predicate.m_params.size() != expr.m_args.size()) {
        throw std::invalid_argument(name + " takes " +
                                    std::to_string(predicate.m_params.size()) +
                                    " arguments");
    }
    if (m_call_depth >= k_max_call_depth) {
        throw std::invalid_argument("predicate " + name +
                                    " calls nested too deep");
    }
    const auto caller = std::make_shared<const Env>(env);
    Env inner;
    for (std::size_t i = 0; i < expr.m_args.size(); ++i) {
        inner.m_names[predicate.m_params[i]] =
            Binding{expr.m_args[i].get(), caller, std::nullopt};
    }
    ++m_call_depth;
    try {
        const Fid out = boolean(eval(*predicate.m_body, step, inner));
        --m_call_depth;
        return Value{out};
    } catch (...) {
        --m_call_depth;
        throw;
    }
}

// `forall x in T. e` as the conjunction of e over T's values, `exists` as the
// disjunction.
Value Lowering::quantifier(const Expr& expr, int step, const Env& env) {
    const ResolvedType type = resolve(*expr.m_type);
    if (!type.m_dims.empty()) {
        throw std::invalid_argument("a quantifier over an array type");
    }
    std::vector<Value> values;
    switch (type.m_kind) {
        case TypeExpr::Kind::Bool:
            values = {Value{m_f.bottom()}, Value{m_f.top()}};
            break;
        case TypeExpr::Kind::Int:
            if (type.m_hi - type.m_lo >= k_case_limit) {
                throw Unsupported("a quantifier over a domain too large");
            }
            for (std::int64_t value = type.m_lo; value <= type.m_hi; ++value) {
                values.push_back(Value{value});
            }
            break;
        case TypeExpr::Kind::Enum:
            for (std::size_t i = 0; i < type.m_values.size(); ++i) {
                values.push_back(
                    Value{EnumLit{type.m_values[i], static_cast<int>(i)}});
            }
            break;
        case TypeExpr::Kind::Alias:
            break;
    }
    std::vector<Fid> parts;
    for (Value& value : values) {
        Env inner = env;
        inner.m_names[expr.m_var] = Binding{nullptr, nullptr, std::move(value)};
        parts.push_back(boolean(eval(*expr.m_args[0], step, inner)));
    }
    return Value{expr.m_name == "forall" ? m_f.conj(parts) : m_f.disj(parts)};
}

Cases Lowering::cases(const Value& value, bool limited) {
    if (std::holds_alternative<Cases>(value.m_value)) {
        return std::get<Cases>(value.m_value);
    }
    if (std::holds_alternative<EnumLit>(value.m_value)) {
        Cases out;
        out.add(std::get<EnumLit>(value.m_value), m_f.top());
        return out;
    }
    if (is_const(value)) {
        Cases out;
        out.add(std::get<std::int64_t>(value.m_value), m_f.top());
        return out;
    }
    if (std::holds_alternative<BitVector>(value.m_value)) {
        const auto& bit_vec = std::get<BitVector>(value.m_value);
        if (limited && bit_vec.m_n > k_case_limit) {
            throw Unsupported("arithmetic over domains too large to enumerate");
        }
        Cases out;
        for (std::int64_t i = 0; i < bit_vec.m_n; ++i) {
            out.add(bit_vec.m_off + i,
                    value_eq(m_f, bit_vec.m_bits, bit_vec.m_n, i));
        }
        return out;
    }
    throw std::invalid_argument("a Boolean where a value is needed");
}

// lhs op rhs over integers or enumerations, through the bit-vector comparators
// where one side is a variable.
Fid Lowering::compare(const std::string& oper_in, Value lhs, Value rhs) {
    std::string oper = oper_in;
    if (std::holds_alternative<BitVector>(rhs.m_value) &&
        !std::holds_alternative<BitVector>(lhs.m_value)) {
        std::swap(lhs, rhs);
        oper = flip(oper);
    }
    if (std::holds_alternative<BitVector>(lhs.m_value)) {
        const BitVector& left = std::get<BitVector>(lhs.m_value);
        if (std::holds_alternative<BitVector>(rhs.m_value) &&
            std::get<BitVector>(rhs.m_value).m_off == left.m_off) {
            return decoded_compare(m_f, oper, left,
                                   std::get<BitVector>(rhs.m_value));
        }
        std::vector<Fid> parts;
        for (const auto& [key, guard] : cases(rhs, true).m_items) {
            parts.push_back(
                m_f.conj({guard, const_compare(m_f, oper, left, key)}));
        }
        return m_f.disj(parts);
    }
    Cases left = cases(lhs, false);
    Cases right = cases(rhs, false);
    const auto has_enum = [](const Cases& side) {
        return std::any_of(
            side.m_items.begin(), side.m_items.end(), [](const auto& item) {
                return std::holds_alternative<EnumLit>(item.first);
            });
    };
    if (oper != "=" && oper != "!=" && (has_enum(left) || has_enum(right))) {
        std::tie(left, right) = enum_ordinals(left, right);
    }
    if (static_cast<std::int64_t>(left.m_items.size() * right.m_items.size()) >
        k_case_limit * k_case_limit) {
        throw Unsupported("a comparison over domains too large to enumerate");
    }
    std::vector<Fid> parts;
    for (const auto& [lkey, lguard] : left.m_items) {
        for (const auto& [rkey, rguard] : right.m_items) {
            if (test(oper, lkey, rkey)) {
                parts.push_back(m_f.conj({lguard, rguard}));
            }
        }
    }
    return m_f.disj(parts);
}

Value Lowering::binary(const std::string& oper, const Value& lhs,
                       const Value& rhs) {
    if (oper == "&" || oper == "|" || oper == "->" || oper == "<->" ||
        oper == "xor") {
        const Fid left = boolean(lhs);
        const Fid right = boolean(rhs);
        if (oper == "&") {
            return Value{m_f.conj({left, right})};
        }
        if (oper == "|") {
            return Value{m_f.disj({left, right})};
        }
        if (oper == "->") {
            return Value{m_f.imp(left, right)};
        }
        if (oper == "<->") {
            return Value{m_f.iff(left, right)};
        }
        return Value{m_f.neg(m_f.iff(left, right))};
    }
    if ((oper == "=" || oper == "!=") && is_formula(lhs) && is_formula(rhs)) {
        const Fid equal = m_f.iff(boolean(lhs), boolean(rhs));
        return Value{oper == "=" ? equal : m_f.neg(equal)};
    }
    if (is_formula(lhs) || is_formula(rhs)) {
        throw std::invalid_argument("a Boolean operand of " + oper);
    }
    if (is_test(oper)) {
        return Value{compare(oper, lhs, rhs)};
    }
    return arith(oper, lhs, rhs);
}

Value Lowering::arith(const std::string& oper, const Value& lhs,
                      const Value& rhs) {
    if (is_const(lhs) && is_const(rhs)) {
        const std::optional<std::int64_t> out =
            int_op(oper, std::get<std::int64_t>(lhs.m_value),
                   std::get<std::int64_t>(rhs.m_value));
        if (!out.has_value()) {
            throw std::invalid_argument("a division by zero");
        }
        return Value{*out};
    }
    if ((oper == "+" || oper == "-") &&
        std::holds_alternative<BitVector>(lhs.m_value) && is_const(rhs)) {
        BitVector out = std::get<BitVector>(lhs.m_value);
        const std::int64_t shift = std::get<std::int64_t>(rhs.m_value);
        out.m_off += oper == "+" ? shift : -shift;
        return Value{std::move(out)};
    }
    if (oper == "+" && std::holds_alternative<BitVector>(rhs.m_value) &&
        is_const(lhs)) {
        BitVector out = std::get<BitVector>(rhs.m_value);
        out.m_off += std::get<std::int64_t>(lhs.m_value);
        return Value{std::move(out)};
    }
    const Cases left = cases(lhs, true);
    const Cases right = cases(rhs, true);
    std::vector<std::pair<std::int64_t, std::vector<Fid>>> groups;
    for (const auto& [lkey, lguard] : left.m_items) {
        for (const auto& [rkey, rguard] : right.m_items) {
            const std::optional<std::int64_t> value = int_op(oper, lkey, rkey);
            if (!value.has_value()) {
                continue;
            }
            auto group = std::find_if(
                groups.begin(), groups.end(),
                [&value](const auto& entry) { return entry.first == *value; });
            if (group == groups.end()) {
                groups.emplace_back(*value, std::vector<Fid>{});
                group = std::prev(groups.end());
            }
            group->second.push_back(m_f.conj({lguard, rguard}));
        }
    }
    Cases out;
    for (const auto& [value, parts] : groups) {
        out.add(value, m_f.disj(parts));
    }
    return Value{std::move(out)};
}

}  // namespace spectra::internal
