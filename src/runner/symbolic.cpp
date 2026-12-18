#include "runner/symbolic.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "formula_key.hpp"
#include "prop_formula.hpp"
#include "prop_formula/atoms.hpp"
#include "runner/tool_paths.hpp"
#include "tlsf/specification.hpp"

namespace symbolic {

namespace {

// A TLSF conjunct's tag, as tlsf::specification_sides writes it: the side
// ('a' or 'g'), the section's index within that side, and a unit separator.
struct Tagged {
    char m_side = 'a';
    std::size_t m_section = 0;
    std::string m_ltl;
};

std::optional<Tagged> untag(const std::string& conjunct) {
    const std::size_t separator = conjunct.find('\x1f');
    if (separator != 2 || (conjunct[0] != 'a' && conjunct[0] != 'g') ||
        conjunct[1] < '0' || conjunct[1] > '2') {
        return std::nullopt;
    }
    return Tagged{conjunct[0], static_cast<std::size_t>(conjunct[1] - '0'),
                  conjunct.substr(separator + 1)};
}

std::string conj(const std::vector<std::string>& parts) {
    if (parts.empty()) {
        return "true";
    }
    std::string out;
    for (const std::string& part : parts) {
        out += (out.empty() ? "(" : " & (") + part + ")";
    }
    return out;
}

std::string globally(const std::string& ltl) { return "G(" + ltl + ")"; }

std::optional<std::vector<Conjunct>> fretish_roles(
    const SpecificationSides& sides) {
    std::vector<Conjunct> roles;
    roles.reserve(sides.m_assumptions.size() + sides.m_guarantees.size());
    for (const std::string& assumption : sides.m_assumptions) {
        roles.push_back({'A', assumption});
    }
    for (const std::string& guarantee : sides.m_guarantees) {
        roles.push_back({'G', guarantee});
    }
    for (const Conjunct& conjunct : roles) {
        if (conjunct.m_ltl.find('\x1f') != std::string::npos) {
            return std::nullopt;
        }
    }
    return roles;
}

// The six TLSF sections, indexed within each side as
// tlsf::assumption_sections_of and guarantee_sections_of index them.
struct Sections {
    std::array<std::vector<std::string>, 3> m_assumption;  // θe, ψe, φe
    std::array<std::vector<std::string>, 3> m_guarantee;   // θs, ψs, φs
};

std::optional<Sections> sections_of(const SpecificationSides& sides) {
    Sections sections;
    for (const auto* side : {&sides.m_assumptions, &sides.m_guarantees}) {
        const bool assumption = side == &sides.m_assumptions;
        for (const std::string& conjunct : *side) {
            const std::optional<Tagged> tagged = untag(conjunct);
            if (!tagged.has_value() ||
                tagged->m_side != (assumption ? 'a' : 'g')) {
                return std::nullopt;
            }
            (assumption ? sections.m_assumption
                        : sections.m_guarantee)[tagged->m_section]
                .push_back(tagged->m_ltl);
        }
    }
    return sections;
}

void add_roles(std::vector<Conjunct>& roles, char role,
               const std::vector<std::string>& formulas, bool globally_wrap) {
    for (const std::string& ltl : formulas) {
        roles.push_back({role, globally_wrap ? globally(ltl) : ltl});
    }
}

// The TLSF lowering, `tlsf::Specification::to_ltl_formula`, by role:
//   θe → (θs ∧ (ψs W ¬ψe) ∧ ((G ψe ∧ φe) → (G ψs ∧ φs)))
// with the weak-until term only under Strict, and ψs in the consequent only
// otherwise. θe is H, θs is O, the weak-until term is one O conjunct, G ψe and
// φe are A, and G ψs and φs are G. An implication with an empty consequent
// is absent from the lowering, so its assumptions are left out.
std::optional<std::vector<Conjunct>> tlsf_roles(const SpecificationSides& sides,
                                                bool strict) {
    const std::optional<Sections> sections = sections_of(sides);
    if (!sections.has_value()) {
        return std::nullopt;
    }
    const auto& [initially, require, assume] = sections->m_assumption;
    const auto& [preset, assert_, guarantee] = sections->m_guarantee;
    std::vector<Conjunct> roles;
    add_roles(roles, 'H', initially, false);
    add_roles(roles, 'O', preset, false);
    if (strict && !assert_.empty()) {
        roles.push_back(
            {'O', "(" + conj(assert_) + ") W (!(" + conj(require) + "))"});
    }
    const bool has_consequent =
        (!strict && !assert_.empty()) || !guarantee.empty();
    if (!has_consequent) {
        return roles;
    }
    add_roles(roles, 'A', require, true);
    add_roles(roles, 'A', assume, false);
    if (!strict) {
        add_roles(roles, 'G', assert_, true);
    }
    add_roles(roles, 'G', guarantee, false);
    return roles;
}

// Whether the TLSF semantics @p scope names is a Strict one, or nullopt when it
// names none.
std::optional<bool> strictness_of(const std::string& scope) {
    for (const tlsf::Semantics semantics :
         {tlsf::Semantics::MealyStandard, tlsf::Semantics::MealyStrict,
          tlsf::Semantics::MooreStandard, tlsf::Semantics::MooreStrict}) {
        if (scope == "tlsf" + std::to_string(static_cast<int>(semantics))) {
            return semantics == tlsf::Semantics::MealyStrict ||
                   semantics == tlsf::Semantics::MooreStrict;
        }
    }
    return std::nullopt;
}

bool is_nonconstant_boolean(const Formula& formula) {
    if (!formula.is_propositional()) {
        return false;
    }
    return formula.kind() != Formula::Kind::Atom ||
           !is_constant_atom(formula.to_string());
}

}  // namespace

std::optional<std::vector<Conjunct>> roles_of(const SpecificationSides& sides) {
    if (sides.m_assumptions.empty() && sides.m_guarantees.empty()) {
        return std::nullopt;
    }
    if (sides.m_scope.empty() ||
        sides.m_scope == SpecificationSides::k_psp_scope) {
        return fretish_roles(sides);
    }
    if (const std::optional<bool> strict = strictness_of(sides.m_scope)) {
        return tlsf_roles(sides, *strict);
    }
    return std::nullopt;
}

std::vector<BreachConjunct> breach_conjuncts(const SpecificationSides& sides) {
    const std::optional<std::vector<Conjunct>> roles = roles_of(sides);
    if (!roles.has_value()) {
        return {};
    }
    std::vector<BreachConjunct> conjuncts;
    for (const Conjunct& conjunct : *roles) {
        conjuncts.push_back(
            {conjunct.m_role == 'G' ? "GD" : std::string(1, conjunct.m_role),
             conjunct.m_ltl});
    }
    // The TLSF guarantees that are no G conjunct of the query.
    const std::optional<bool> strict = strictness_of(sides.m_scope);
    const std::optional<Sections> sections =
        strict.has_value() ? sections_of(sides) : std::nullopt;
    if (strict.has_value() && sections.has_value()) {
        const auto& [preset, assert_, guarantee] = sections->m_guarantee;
        for (const std::string& ltl : preset) {
            conjuncts.push_back({"D", ltl});
        }
        if (*strict) {
            for (const std::string& ltl : assert_) {
                conjuncts.push_back({"D", globally(ltl)});
            }
        }
    }
    return conjuncts;
}

bool screened_out(const Conjunct& conjunct) {
    const std::optional<Formula> parsed = Formula::try_parse(conjunct.m_ltl);
    if (!parsed.has_value()) {
        return false;
    }
    if (conjunct.m_role == 'H') {
        return !parsed->is_propositional();
    }
    if (conjunct.m_role != 'A' && conjunct.m_role != 'G') {
        return false;
    }
    // G F G p is F G p, which has no deterministic Büchi automaton.
    // Views, so peeling a run of G costs nothing per level.
    Formula::Subtree node = parsed->root();
    while (node.kind() == Formula::Kind::Globally) {
        node = node.child();
    }
    if (node.kind() != Formula::Kind::Eventually) {
        return false;
    }
    const Formula::Subtree inner = node.child();
    if (inner.kind() != Formula::Kind::Globally) {
        return false;
    }
    return is_nonconstant_boolean(inner.child().formula());
}

std::string decline_key(const Conjunct& conjunct) {
    return std::string(1, conjunct.m_role) +
           formula_key::renamed(conjunct.m_ltl);
}

std::string query_text(const std::vector<Conjunct>& conjuncts,
                       const std::vector<std::string>& inputs,
                       const std::vector<std::string>& outputs) {
    auto join = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) {
            out += (out.empty() ? "" : ",") + name;
        }
        return out;
    };
    std::string text = join(inputs) + "\n" + join(outputs) + "\n";
    for (const Conjunct& conjunct : conjuncts) {
        text += std::string(1, conjunct.m_role) + " " + conjunct.m_ltl + "\n";
    }
    return text;
}

Outcome read_outcome(const ProcessResult& result, std::size_t n_conjuncts) {
    Outcome outcome;
    if (result.m_timed_out) {
        return outcome;
    }
    const std::string& output = result.m_output;
    if (result.m_exit_code == 0 && output == "REALIZABLE\n") {
        outcome.m_verdict = true;
    } else if (result.m_exit_code == 0 && output == "UNREALIZABLE\n") {
        outcome.m_verdict = false;
    } else if (result.m_exit_code == 2 &&
               output.rfind("UNSUPPORTED ", 0) == 0) {
        outcome.m_declined = true;
        const std::size_t start = std::string("UNSUPPORTED ").size();
        const std::size_t end = output.find(' ', start);
        const std::string index = output.substr(start, end - start);
        if (!index.empty() && index != "-1" &&
            index.find_first_not_of("0123456789") == std::string::npos) {
            const std::size_t value = std::stoul(index);
            if (value < n_conjuncts) {
                outcome.m_declined_index = value;
            }
        }
    } else {
        outcome.m_error = true;
    }
    return outcome;
}

}  // namespace symbolic

const ToolPath& symgame_path_source() {
#ifdef SYMGAME_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_SYMGAME_PATH", SYMGAME_PATH);
#else
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_SYMGAME_PATH", "");
#endif
    return k_path;
}
