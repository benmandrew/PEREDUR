#pragma once

/// @file tlsf/ordered_language.hpp
/// @brief OrderedLanguage<tlsf::Specification>: the traits through which the
///        order-directed mechanisms read TLSF.

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "genetic/order_step.hpp"
#include "genetic/ordered_language.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/order_moves.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

/// Realizability of @p spec by ltlsynt over its lowering, memoised.
std::optional<bool> check_realizability(const Specification& spec);

}  // namespace tlsf

/// TLSF: the members that maximality removal, the novelty objective and the
/// output climb read, each forwarding to the tlsf:: function of the same
/// role. A requirement is one conjunct with its section (tlsf::OrderedSlot),
/// and a slot list is one side's three sections in order. Two slots are
/// related only within one section, and no step crosses a chain, so the
/// climb takes each step whole. The breeding traits (pools,
/// join, meet, keyword similarity) are left out: TLSF breeds through
/// tlsf_mutate and tlsf_crossover, not through the order-directed operators,
/// and tlsf_mutate does its own blame narrowing.
template <>
struct OrderedLanguage<tlsf::Specification> {
    using Requirement = tlsf::OrderedSlot;
    using Field = tlsf::SlotField;
    using ChainValue = std::size_t;
    using Step = tlsf::Step;
    using Implication = tlsf::RequirementImplication;

    static std::vector<Requirement> assumptions(
        const tlsf::Specification& spec) {
        return tlsf::assumption_slots(spec);
    }

    static std::vector<Requirement> guarantees(
        const tlsf::Specification& spec) {
        return tlsf::guarantee_slots(spec);
    }

    static bool is_live(const Requirement& req) { return !req.m_removed; }

    static const std::string& lowering(const Requirement& req) {
        return *req.m_key;
    }

    static bool requirement_implies(const Requirement& stronger,
                                    const Requirement& weaker) {
        return tlsf::requirement_implies(stronger, weaker);
    }

    static bool spec_implies_by_rule(const tlsf::Specification& stronger,
                                     const tlsf::Specification& weaker) {
        return tlsf::spec_implies_by_rule(stronger, weaker);
    }

    static bool spec_implies_by_rule(
        const tlsf::Specification& from, const tlsf::Specification& dest,
        const std::unordered_set<std::string>& from_guarantees,
        const std::unordered_set<std::string>& dest_assumptions,
        const Implication& implies) {
        return tlsf::spec_implies_by_rule(from, dest, from_guarantees,
                                          dest_assumptions, implies);
    }

    static std::unordered_set<std::string> live_lowerings(
        const std::vector<Requirement>& reqs) {
        return tlsf::live_lowerings(reqs);
    }

    static MoveOrder classify_move(const tlsf::Specification& parent,
                                   const tlsf::Specification& child) {
        return tlsf::classify_move(parent, child);
    }

    /// The name `run.json` gives @p field in the climb's per-step counts.
    static const char* field_name(Field field) {
        switch (field) {
            case Field::Formula:
                return "formula";
        }
        return "unknown";
    }

    static std::vector<Step> steps_towards(
        const tlsf::Specification& current,
        const tlsf::Specification& original) {
        return tlsf::steps_towards(current, original);
    }

    /// None: Site steps (`[filters] climb_formula_sites`) are FRETISH and PSP
    /// only, and the TLSF path never reads the key.
    static std::vector<Step> site_steps(
        const tlsf::Specification& /*current*/,
        const tlsf::Specification& /*original*/) {
        return {};
    }

    static std::vector<ChainValue> step_chain(
        const tlsf::Specification& /*current*/, const Step& /*step*/) {
        return {};
    }

    static std::optional<tlsf::Specification> with_slot_value(
        const tlsf::Specification& /*current*/, StepSide /*side*/,
        std::size_t /*slot*/, const ChainValue& /*value*/) {
        return std::nullopt;
    }

    static std::optional<bool> check_realizability(
        const tlsf::Specification& spec) {
        return tlsf::check_realizability(spec);
    }
};
