#include "tlsf/order_moves.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "genetic/order_step.hpp"
#include "prop_formula.hpp"
#include "runner/spot.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/ordered_language.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

constexpr std::array<SectionKind, 6> k_sections{
    SectionKind::Initially, SectionKind::Preset, SectionKind::Require,
    SectionKind::Assume,    SectionKind::Assert, SectionKind::Guarantee};

constexpr std::array<SectionKind, 3> k_assumption_sections{
    SectionKind::Initially, SectionKind::Require, SectionKind::Assume};

constexpr std::array<SectionKind, 3> k_guarantee_sections{
    SectionKind::Preset, SectionKind::Assert, SectionKind::Guarantee};

const Section& section_of(const Specification& spec, SectionKind kind) {
    return *sections_of(spec)[static_cast<std::size_t>(kind)];
}

Section& section_of(Specification& spec, SectionKind kind) {
    return *mutable_sections_of(spec)[static_cast<std::size_t>(kind)];
}

// Whether @p formula is propositional over @p signals and the constants.
bool propositional_over(const Formula& formula,
                        const std::vector<std::string>& signals) {
    if (!formula.is_propositional()) {
        return false;
    }
    bool inside = true;
    formula.visit_post_order([&](Formula::Kind /*kind*/,
                                 const std::string* atom) {
        if (atom == nullptr || *atom == "true" || *atom == "false") {
            return;
        }
        if (std::find(signals.begin(), signals.end(), *atom) == signals.end()) {
            inside = false;
        }
    });
    return inside;
}

std::optional<Formula> unboxed(const Formula& formula) {
    if (formula.kind() != Formula::Kind::Globally) {
        return std::nullopt;
    }
    return formula.unary_child();
}

Formula boxed(const Formula& formula) {
    return Formula::make_unary(Formula::Kind::Globally, formula);
}

// The sections on @p side, in the order its slot list reads them.
const std::array<SectionKind, 3>& side_sections(StepSide side) {
    return side == StepSide::Assumption ? k_assumption_sections
                                        : k_guarantee_sections;
}

StepSide side_of(SectionKind kind) {
    return is_guarantee_section(kind) ? StepSide::Guarantee
                                      : StepSide::Assumption;
}

// The index in the side's slot list of entry @p index of section @p kind.
std::size_t flat_slot(const Specification& spec, SectionKind kind,
                      std::size_t index) {
    std::size_t offset = 0;
    for (const SectionKind section : side_sections(side_of(kind))) {
        if (section == kind) {
            return offset + index;
        }
        offset += section_of(spec, section).size();
    }
    assert(false && "a section is on its own side");
    return offset;
}

void keep_if_stronger(const Specification& current, Step step,
                      std::vector<Step>& steps) {
    if (classify_move(current, step.m_result) == MoveOrder::Stronger) {
        steps.push_back(std::move(step));
    }
}

// Formula steps on one side: a live slot whose formula differs from the
// original's live one takes the original's.
void formula_steps(const Specification& current, const Specification& original,
                   StepSide side, std::vector<Step>& steps) {
    for (const SectionKind kind : side_sections(side)) {
        const Section& now = section_of(current, kind);
        const Section& was = section_of(original, kind);
        for (std::size_t i = 0; i < std::min(now.size(), was.size()); ++i) {
            if (now[i].m_removed || was[i].m_removed ||
                now[i].m_formula == was[i].m_formula) {
                continue;
            }
            Step step;
            step.m_kind = StepKind::Field;
            step.m_side = side;
            step.m_slot = flat_slot(current, kind, i);
            step.m_field = SlotField::Formula;
            step.m_result = current;
            section_of(step.m_result, kind)[i].m_formula = was[i].m_formula;
            keep_if_stronger(current, std::move(step), steps);
        }
    }
}

}  // namespace

std::optional<Formula> moved_formula(const Specification& spec,
                                     SectionKind from, SectionKind dest,
                                     const Formula& formula) {
    using K = SectionKind;
    if ((from == K::Preset && dest == K::Guarantee) ||
        (from == K::Initially && dest == K::Assume)) {
        return formula;
    }
    if (from == K::Guarantee && dest == K::Preset) {
        if (propositional_over(formula, spec.m_outputs)) {
            return formula;
        }
        return std::nullopt;
    }
    if (from == K::Assume && dest == K::Initially) {
        if (propositional_over(formula, spec.m_inputs)) {
            return formula;
        }
        return std::nullopt;
    }
    if ((from == K::Assert && dest == K::Guarantee) ||
        (from == K::Require && dest == K::Assume)) {
        return boxed(formula);
    }
    if ((from == K::Guarantee && dest == K::Assert) ||
        (from == K::Assume && dest == K::Require)) {
        return unboxed(formula);
    }
    return std::nullopt;
}

std::vector<SectionMove> section_moves(const Specification& spec) {
    std::vector<SectionMove> moves;
    for (const SectionKind from : k_sections) {
        const Section& section = section_of(spec, from);
        for (std::size_t i = 0; i < section.size(); ++i) {
            if (section[i].m_removed) {
                continue;
            }
            for (const SectionKind dest : k_sections) {
                if (dest != from &&
                    moved_formula(spec, from, dest, section[i].m_formula)
                        .has_value()) {
                    moves.push_back({from, i, dest});
                }
            }
        }
    }
    return moves;
}

Specification apply_section_move(const Specification& spec,
                                 const SectionMove& move) {
    Specification moved = spec;
    SectionEntry& source = section_of(moved, move.m_from)[move.m_index];
    const std::optional<Formula> formula =
        moved_formula(spec, move.m_from, move.m_to, source.m_formula);
    assert(formula.has_value() && !source.m_removed);
    source.m_removed = true;
    section_of(moved, move.m_to).emplace_back(*formula);
    return moved;
}

std::vector<Step> steps_towards(const Specification& current,
                                const Specification& original) {
    std::vector<Step> steps;
    if (current.m_semantics != original.m_semantics ||
        current.m_inputs != original.m_inputs ||
        current.m_outputs != original.m_outputs) {
        return steps;
    }
    for (const StepSide side : {StepSide::Assumption, StepSide::Guarantee}) {
        formula_steps(current, original, side, steps);
    }
    // A guarantee a removal tombstoned comes back as it was.
    for (const SectionKind kind : k_guarantee_sections) {
        const Section& now = section_of(current, kind);
        const Section& was = section_of(original, kind);
        for (std::size_t i = 0; i < std::min(now.size(), was.size()); ++i) {
            if (!now[i].m_removed || was[i].m_removed) {
                continue;
            }
            Step step;
            step.m_kind = StepKind::Restore;
            step.m_side = StepSide::Guarantee;
            step.m_slot = flat_slot(current, kind, i);
            step.m_result = current;
            section_of(step.m_result, kind)[i].m_removed = false;
            keep_if_stronger(current, std::move(step), steps);
        }
    }
    // An assumption the search appended goes.
    for (const SectionKind kind : k_assumption_sections) {
        const Section& now = section_of(current, kind);
        for (std::size_t j = section_of(original, kind).size(); j < now.size();
             ++j) {
            if (now[j].m_removed) {
                continue;
            }
            Step step;
            step.m_kind = StepKind::DropAssumption;
            step.m_side = StepSide::Assumption;
            step.m_slot = flat_slot(current, kind, j);
            step.m_result = current;
            Section& section = section_of(step.m_result, kind);
            section.erase(section.begin() + static_cast<std::ptrdiff_t>(j));
            keep_if_stronger(current, std::move(step), steps);
        }
    }
    return steps;
}

std::optional<bool> check_realizability(const Specification& spec) {
    return global_real_checker().check_realizability_ltl(
        spec.to_game_ltl(), spec.m_inputs, spec.m_outputs,
        specification_sides(spec));
}

}  // namespace tlsf
