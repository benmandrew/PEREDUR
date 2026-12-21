#pragma once

// Hash-consed propositional formulae over timed atoms, the working form of the
// Spectra lowering: an atom read k steps on is one node, and the connectives
// simplify as they are built (units, zeros, duplicates, complements), as the
// Python importer's Formulas class does. Private to src/spectra.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "prop_formula.hpp"

namespace spectra::internal {

/// A formula's id in its Formulas table.
struct Fid {
    std::uint32_t m_id = 0;
    friend bool operator==(Fid lhs, Fid rhs) { return lhs.m_id == rhs.m_id; }
    friend bool operator!=(Fid lhs, Fid rhs) { return lhs.m_id != rhs.m_id; }
    friend bool operator<(Fid lhs, Fid rhs) { return lhs.m_id < rhs.m_id; }
};

class Formulas {
   public:
    enum class Op : std::uint8_t { True, False, Ap, Not, And, Or, Iff, Imp };

    Formulas();

    [[nodiscard]] Fid top() const { return m_true; }
    [[nodiscard]] Fid bottom() const { return m_false; }

    /// The atom @p name read @p step steps on.
    Fid atom(const std::string& name, int step = 0);
    Fid neg(Fid arg);
    Fid conj(const std::vector<Fid>& items);
    Fid disj(const std::vector<Fid>& items);
    Fid iff(Fid lhs, Fid rhs);
    Fid imp(Fid lhs, Fid rhs);

    /// Whether the formula reads any atom after the current step.
    bool is_temporal(Fid arg);
    /// The (atom, step) pairs the formula reads.
    [[nodiscard]] std::set<std::pair<std::string, int>> timed_atoms(
        Fid arg) const;
    /// The atoms the formula reads, at any step.
    [[nodiscard]] std::set<std::string> atoms(Fid arg) const;
    /// The formula with each atom replaced by @p replace(name, step). The
    /// callback may add nodes to this table.
    Fid substitute(Fid arg,
                   const std::function<Fid(const std::string&, int)>& replace);

    /// The formula as a Formula, an atom read k steps on under k `X`, an
    /// n-ary connective folded to the left.
    /// @throws Unsupported when the tree would be too large to write out.
    [[nodiscard]] Formula render(Fid arg) const;

   private:
    struct Node {
        Op m_op = Op::True;
        std::string m_name;
        int m_step = 0;
        std::vector<Fid> m_kids;
    };
    using Key = std::tuple<Op, std::string, int, std::vector<std::uint32_t>>;

    std::vector<Node> m_nodes;
    std::map<Key, Fid> m_index;
    std::map<std::uint32_t, bool> m_temporal;
    Fid m_true;
    Fid m_false;

    Fid make(Node node);
    Fid nary(Op oper, const std::vector<Fid>& items);
    void render_into(Fid arg, Formula::Builder& out) const;
    std::size_t tree_size(Fid arg,
                          std::map<std::uint32_t, std::size_t>& sizes) const;
};

}  // namespace spectra::internal
