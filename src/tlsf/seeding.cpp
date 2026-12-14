#include "tlsf/seeding.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

using Kind = Formula::Kind;

// Which way replacing a node by a stronger one moves the whole conjunct, as in
// src/genetic/monotone.cpp: Positive strengthens it, Negative weakens it, and
// under a biconditional nothing is known.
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

std::pair<Polarity, Polarity> child_polarities(Kind kind, Polarity polarity) {
    switch (kind) {
        case Kind::Not:
            return {flip(polarity), flip(polarity)};
        case Kind::Implies:
            return {flip(polarity), polarity};
        case Kind::Iff:
            return {Polarity::Indeterminate, Polarity::Indeterminate};
        default:
            return {polarity, polarity};
    }
}

// The signals one conjunct's edits draw from, each with its side.
struct Pool {
    std::vector<std::string> m_inputs;
    std::vector<std::string> m_outputs;
};

// One edited version of a (sub)formula and its class.
struct Variant {
    std::string m_edit;
    Formula m_formula;
    SeedRelation m_relation;
};

// The atom of a literal: `a` or `!a`, `a` not a constant.
std::optional<std::string> literal_atom(const Formula& formula) {
    if (std::optional<std::string> name = formula.atom_name()) {
        if (is_constant_atom(*name)) {
            return std::nullopt;
        }
        return name;
    }
    if (formula.kind() == Kind::Not) {
        if (const std::optional<Formula> child = formula.unary_child()) {
            if (child->kind() == Kind::Atom) {
                return literal_atom(*child);
            }
        }
    }
    return std::nullopt;
}

bool contains(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

// Every literal over a pool signal other than @p atom, positive first.
std::vector<Formula> other_literals(const Pool& pool, const std::string& atom) {
    std::vector<Formula> literals;
    for (const std::vector<std::string>* side :
         {&pool.m_inputs, &pool.m_outputs}) {
        for (const std::string& name : *side) {
            if (name == atom) {
                continue;
            }
            const Formula positive = Formula::make_atom(name);
            literals.push_back(positive);
            literals.push_back(Formula::make_unary(Kind::Not, positive));
        }
    }
    return literals;
}

// The edits at a literal @p formula over @p atom.
void literal_edits(const Formula& formula, const std::string& atom,
                   Polarity polarity, const Pool& pool,
                   std::vector<Variant>& out) {
    const bool negated = formula.kind() == Kind::Not;
    if (polarity != Polarity::Indeterminate) {
        const bool narrow = polarity == Polarity::Positive;
        for (const Formula& other : other_literals(pool, atom)) {
            out.push_back({narrow ? "narrow-literal" : "widen-literal",
                           Formula::make_binary(narrow ? Kind::And : Kind::Or,
                                                formula, other),
                           SeedRelation::Stronger});
        }
    }
    const Formula bare = Formula::make_atom(atom);
    out.push_back({"flip-literal",
                   negated ? bare : Formula::make_unary(Kind::Not, bare),
                   SeedRelation::Sideways});
    const std::vector<std::string>& same_side =
        contains(pool.m_inputs, atom) ? pool.m_inputs : pool.m_outputs;
    if (!contains(same_side, atom)) {
        return;
    }
    for (const std::string& name : same_side) {
        if (name == atom) {
            continue;
        }
        const Formula swapped = Formula::make_atom(name);
        out.push_back(
            {"swap-signal",
             negated ? Formula::make_unary(Kind::Not, swapped) : swapped,
             SeedRelation::Sideways});
    }
}

// The edits at a unary root @p kind over @p child.
void unary_root_edits(Kind kind, const Formula& child, Polarity polarity,
                      std::vector<Variant>& out) {
    if (polarity == Polarity::Positive && kind == Kind::Eventually) {
        out.push_back({"tighten-eventually",
                       Formula::make_unary(Kind::Next, child),
                       SeedRelation::Stronger});
        out.push_back({"eventually-to-always",
                       Formula::make_unary(Kind::Globally, child),
                       SeedRelation::Stronger});
    } else if (polarity == Polarity::Negative && kind == Kind::Globally) {
        out.push_back({"always-to-eventually",
                       Formula::make_unary(Kind::Eventually, child),
                       SeedRelation::Stronger});
    } else if (polarity == Polarity::Negative && kind == Kind::Next) {
        out.push_back({"next-to-eventually",
                       Formula::make_unary(Kind::Eventually, child),
                       SeedRelation::Stronger});
    }
}

// The edits at a binary root @p kind over @p left and @p right.
void binary_root_edits(Kind kind, const Formula& left, const Formula& right,
                       Polarity polarity, std::vector<Variant>& out) {
    if (polarity == Polarity::Positive) {
        if (kind == Kind::Or) {
            out.push_back({"drop-disjunct", left, SeedRelation::Stronger});
            out.push_back({"drop-disjunct", right, SeedRelation::Stronger});
        } else if (kind == Kind::Implies) {
            out.push_back({"drop-antecedent", right, SeedRelation::Stronger});
        } else if (kind == Kind::WeakUntil) {
            out.push_back({"strong-until",
                           Formula::make_binary(Kind::Until, left, right),
                           SeedRelation::Stronger});
        }
    } else if (polarity == Polarity::Negative) {
        if (kind == Kind::And) {
            out.push_back({"drop-conjunct", left, SeedRelation::Stronger});
            out.push_back({"drop-conjunct", right, SeedRelation::Stronger});
        } else if (kind == Kind::Until) {
            out.push_back({"weak-until",
                           Formula::make_binary(Kind::WeakUntil, left, right),
                           SeedRelation::Stronger});
        }
    }
    if (kind == Kind::Implies) {
        out.push_back({"reverse-implication",
                       // Reversal is the edit.
                       // NOLINTNEXTLINE(readability-suspicious-call-argument)
                       Formula::make_binary(Kind::Implies, right, left),
                       SeedRelation::Sideways});
    }
}

// Every single edit of @p formula, its root's first and then its children's
// left to right, each rebuilt into the whole.
std::vector<Variant> edits_of(const Formula& formula, Polarity polarity,
                              const Pool& pool) {
    std::vector<Variant> out;
    if (const std::optional<std::string> atom = literal_atom(formula)) {
        literal_edits(formula, *atom, polarity, pool, out);
        return out;
    }
    const auto [left_polarity, right_polarity] =
        child_polarities(formula.kind(), polarity);
    if (const std::optional<Formula> child = formula.unary_child()) {
        unary_root_edits(formula.kind(), *child, polarity, out);
        for (Variant& variant : edits_of(*child, left_polarity, pool)) {
            variant.m_formula =
                Formula::make_unary(formula.kind(), variant.m_formula);
            out.push_back(std::move(variant));
        }
    } else if (const std::optional<std::pair<Formula, Formula>> children =
                   formula.binary_children()) {
        binary_root_edits(formula.kind(), children->first, children->second,
                          polarity, out);
        for (Variant& variant :
             edits_of(children->first, left_polarity, pool)) {
            variant.m_formula = Formula::make_binary(
                formula.kind(), variant.m_formula, children->second);
            out.push_back(std::move(variant));
        }
        for (Variant& variant :
             edits_of(children->second, right_polarity, pool)) {
            variant.m_formula = Formula::make_binary(
                formula.kind(), children->first, variant.m_formula);
            out.push_back(std::move(variant));
        }
    }
    return out;
}

constexpr std::array<SectionKind, 3> k_guarantee_kinds = {
    SectionKind::Preset, SectionKind::Assert, SectionKind::Guarantee};
constexpr std::array<SectionKind, 3> k_assumption_kinds = {
    SectionKind::Initially, SectionKind::Require, SectionKind::Assume};

const Section& section_of(const Specification& spec, SectionKind kind) {
    return *sections_of(spec)[static_cast<std::size_t>(kind)];
}

}  // namespace

const char* seed_relation_name(SeedRelation relation) {
    return relation == SeedRelation::Stronger ? "stronger" : "sideways";
}

std::vector<SeededEdit> seeded_edits(const Specification& base) {
    std::vector<SeededEdit> edits;
    for (const SectionKind kind : k_guarantee_kinds) {
        const Pool pool = kind == SectionKind::Preset
                              ? Pool{{}, base.m_outputs}
                              : Pool{base.m_inputs, base.m_outputs};
        const Section& section = section_of(base, kind);
        const std::vector<Formula> live = live_formulae(section);
        for (const std::size_t index : live_indices(section)) {
            if (section[index].m_locked) {
                continue;
            }
            const Formula& original = section[index].m_formula;
            std::set<Formula> seen;
            for (Variant& variant :
                 edits_of(original, Polarity::Positive, pool)) {
                if (variant.m_formula == original ||
                    std::find(live.begin(), live.end(), variant.m_formula) !=
                        live.end() ||
                    !seen.insert(variant.m_formula).second) {
                    continue;
                }
                edits.push_back({kind, index, std::move(variant.m_edit),
                                 std::move(variant.m_formula), false,
                                 variant.m_relation});
            }
        }
    }
    for (const SectionKind kind : k_assumption_kinds) {
        const Section& section = section_of(base, kind);
        for (const std::size_t index : live_indices(section)) {
            if (section[index].m_locked) {
                continue;
            }
            edits.push_back({kind, index, "drop-assumption",
                             section[index].m_formula, true,
                             SeedRelation::Stronger});
        }
    }
    return edits;
}

Specification apply_seeded_edit(const Specification& base,
                                const SeededEdit& edit) {
    Specification edited = base;
    Section& section =
        *mutable_sections_of(edited)[static_cast<std::size_t>(edit.m_section)];
    assert(edit.m_index < section.size() && !section[edit.m_index].m_removed &&
           !section[edit.m_index].m_locked);
    if (edit.m_drop) {
        section[edit.m_index].m_removed = true;
    } else {
        section[edit.m_index].m_formula = edit.m_formula;
    }
    return edited;
}

}  // namespace tlsf
