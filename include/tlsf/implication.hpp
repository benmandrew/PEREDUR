#pragma once

/// @file tlsf/implication.hpp
/// @brief The pair order over TLSF specifications, decided by rule: section
///        by section, along each section's polarity, by Spot's syntactic
///        implication between formulae.

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "genetic/order_step.hpp"
#include "prop_formula.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

/// The six sections, in the order sections_of() lists them.
enum class SectionKind : std::uint8_t {
    Initially,
    Preset,
    Require,
    Assume,
    Assert,
    Guarantee,
};

/// The name of @p section as TLSF spells it.
const char* section_name(SectionKind section);

/// Whether @p section is on the guarantee side (PRESET, ASSERT, GUARANTEE),
/// where it occurs positively in both lowerings; the other three occur
/// negatively.
bool is_guarantee_section(SectionKind section);

/// Whether Spot's syntactic implication proves @p stronger implies @p weaker
/// (see spot_rules::syntactic_implication). Equal formulae, a `true` on the
/// right and a `false` on the left are settled without Spot. Memoised for
/// the life of the process on formula_key::renamed of `stronger -> weaker`,
/// and the verdict is computed from that key, so it does not depend on which
/// spelling arrived first. Thread-safe; launches no process.
bool formula_implies_syntactically(const Formula& stronger,
                                   const Formula& weaker);

/// Whether, within section @p section, an entry @p above makes a
/// specification at least as strong as an entry @p below would: @p above
/// implies @p below in a system section (PRESET, ASSERT, GUARANTEE) and
/// @p below implies @p above in an environment section. Sound and
/// incomplete.
bool entry_implies(SectionKind section, const Formula& above,
                   const Formula& below);

/// One conjunct of a TLSF specification as the order-directed mechanisms read
/// it: its section, its formula, whether it is tombstoned, and a key naming the
/// section and the formula, which the requirement-pair memos key on.
struct OrderedSlot {
    SectionKind m_section = SectionKind::Guarantee;
    Formula m_formula;
    bool m_removed = false;
    /// Interned for the life of the process, so a view of it outlives the
    /// slot list it was read from.
    const std::string* m_key = nullptr;
};

bool operator==(const OrderedSlot& lhs, const OrderedSlot& rhs);

/// The assumption side's conjuncts (INITIALLY, REQUIRE, ASSUME), in order and
/// tombstones included.
std::vector<OrderedSlot> assumption_slots(const Specification& spec);

/// The guarantee side's conjuncts (PRESET, ASSERT, GUARANTEE), in order and
/// tombstones included.
std::vector<OrderedSlot> guarantee_slots(const Specification& spec);

/// entry_implies over two OrderedSlot of one section; false across
/// sections.
bool requirement_implies(const OrderedSlot& stronger,
                         const OrderedSlot& weaker);

/// A proof of one slot implying another, in the shape of requirement_implies.
using RequirementImplication =
    std::function<bool(const OrderedSlot&, const OrderedSlot&)>;

/// The keys of the live entries of @p slots.
std::unordered_set<std::string> live_lowerings(
    const std::vector<OrderedSlot>& slots);

/// Whether specification @p from implies @p dest in the pair order, by rule
/// alone. The two must share their SEMANTICS and signals. Each section is the
/// conjunction of its live entries, as written, a tombstone or an empty
/// section being `true`. A system section of @p from must imply the same
/// section of @p dest, and an environment section of @p dest the same section
/// of @p from. The rule proves a section's implication X ⇒ Y one live entry y
/// of Y at a time: by an entry of X with the same key, by one entry of X that
/// @p implies proves implies y, or by the conjunction of X's live entries
/// implying y syntactically. Each of these gives X ⇒ y, so X implies the
/// conjunction of Y, which is the section's implication; with every section
/// proved, the pair order holds. Entries are compared at any index within the
/// section, since an added assumption appends. No entry is compared across
/// sections: under the pair order a conjunct in one section says nothing about
/// another. Never launches a process: false means unproven.
bool spec_implies_by_rule(
    const Specification& from, const Specification& dest,
    const std::unordered_set<std::string>& from_guarantees,
    const std::unordered_set<std::string>& dest_assumptions,
    const RequirementImplication& implies);

/// spec_implies_by_rule with requirement_implies as the proof.
bool spec_implies_by_rule(const Specification& stronger,
                          const Specification& weaker);

/// How @p child relates to @p parent under spec_implies_by_rule.
MoveOrder classify_move(const Specification& parent,
                        const Specification& child);

}  // namespace tlsf
