#pragma once

#include <string>
#include <unordered_set>

#include "prop_formula.hpp"

// "true" and "false" are logical constants, not user atoms. The parser reads
// them as ordinary atoms (see Formula); they are special-cased downstream
// (requirement_to_ltl, condition_to_string, Formula::simplify) and are boolean
// constants to SPOT and black. Renaming or prefixing one would turn a constant
// into a free atom.
inline bool is_constant_atom(const std::string& name) {
    return name == "true" || name == "false";
}

// Adds the name of every atom in @p formula, temporal operators included, to
// @p out. The constants are atoms by convention (see Formula), so they are
// collected too. src/formula_key.cpp keeps its own walk, which needs the atoms
// in rendering order and without the constants. One walk of the arena: going
// through unary_child() and binary_children() copied every subtree once per
// ancestor.
inline void collect_atoms(const Formula& formula,
                          std::unordered_set<std::string>& out) {
    formula.visit_post_order([&out](Formula::Kind, const std::string* name) {
        if (name != nullptr) {
            out.insert(*name);
        }
    });
}
