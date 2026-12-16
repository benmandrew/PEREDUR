#include "tlsf/order_moves.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "genetic/formula_sites.hpp"
#include "genetic/monotone.hpp"
#include "genetic/order_step.hpp"
#include "prop_formula.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/ordered_language.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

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

// Whether @p stronger implies @p weaker as LTL formulae: true where the rule
// proves it, and otherwise the satisfiability of `stronger & !weaker`, nothing
// where that check is undecided or raises.
std::optional<bool> ltl_implies(const Formula& stronger,
                                const Formula& weaker) {
    if (formula_implies_syntactically(stronger, weaker)) {
        return true;
    }
    const std::string counterexample =
        Formula::make_binary(Formula::Kind::And, stronger,
                             Formula::make_unary(Formula::Kind::Not, weaker))
            .to_string();
    try {
        const std::optional<bool> satisfiable =
            global_sat_checker().check_satisfiability(counterexample);
        if (!satisfiable.has_value()) {
            return std::nullopt;
        }
        return !*satisfiable;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// The live slots on @p side whose formula differs from the original's live
// one, as (section, index) pairs.
std::vector<std::pair<SectionKind, std::size_t>> differing_slots(
    const Specification& current, const Specification& original,
    StepSide side) {
    std::vector<std::pair<SectionKind, std::size_t>> slots;
    for (const SectionKind kind : side_sections(side)) {
        const Section& now = section_of(current, kind);
        const Section& was = section_of(original, kind);
        for (std::size_t i = 0; i < std::min(now.size(), was.size()); ++i) {
            if (!now[i].m_removed && !was[i].m_removed &&
                !(now[i].m_formula == was[i].m_formula)) {
                slots.emplace_back(kind, i);
            }
        }
    }
    return slots;
}

// A step that replaces the formula of entry @p index of section @p kind.
Step formula_step(const Specification& current, StepKind step_kind,
                  StepSide side, SectionKind kind, std::size_t index,
                  const Formula& formula) {
    Step step;
    step.m_kind = step_kind;
    step.m_side = side;
    step.m_slot = flat_slot(current, kind, index);
    step.m_field = SlotField::Formula;
    step.m_result = current;
    section_of(step.m_result, kind)[index].m_formula = formula;
    return step;
}

// Formula steps on one side: a live slot whose formula differs from the
// original's live one takes the original's. Where the rule cannot prove the
// original's formula stronger in the section, the slot has no Field step and
// only site_steps move it.
void formula_steps(const Specification& current, const Specification& original,
                   StepSide side, std::vector<Step>& steps) {
    for (const auto& [kind, index] : differing_slots(current, original, side)) {
        const Formula& was = section_of(original, kind)[index].m_formula;
        keep_if_stronger(
            current,
            formula_step(current, StepKind::Field, side, kind, index, was),
            steps);
    }
}

}  // namespace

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

std::vector<Step> site_steps(const Specification& current,
                             const Specification& original) {
    std::vector<Step> steps;
    if (current.m_semantics != original.m_semantics ||
        current.m_inputs != original.m_inputs ||
        current.m_outputs != original.m_outputs) {
        return steps;
    }
    for (const StepSide side : {StepSide::Assumption, StepSide::Guarantee}) {
        // A stronger guarantee or a weaker assumption strengthens the whole.
        const MonotoneDirection direction = side == StepSide::Guarantee
                                                ? MonotoneDirection::Strengthen
                                                : MonotoneDirection::Weaken;
        for (const auto& [kind, index] :
             differing_slots(current, original, side)) {
            const Formula& now = section_of(current, kind)[index].m_formula;
            const Formula& was = section_of(original, kind)[index].m_formula;
            for (const Formula& candidate :
                 formula_site_candidates(now, was, direction, ltl_implies)) {
                keep_if_stronger(current,
                                 formula_step(current, StepKind::Site, side,
                                              kind, index, candidate),
                                 steps);
            }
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
