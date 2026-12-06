#include "tlsf/implication.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "genetic/order_step.hpp"
#include "prop_formula.hpp"
#include "spot_rules.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

bool is_atom_named(const Formula& formula, const char* name) {
    const std::optional<std::string> atom = formula.atom_name();
    return atom.has_value() && *atom == name;
}

// The verdicts, keyed on formula_key::renamed of `stronger -> weaker`. A
// verdict is invariant under renaming atoms, so the renamed key is the one
// CLAUDE.md's cache rule allows, and the verdict is computed from the key's
// own formula, so it cannot depend on the spelling that arrived first.
struct SyntacticMemo {
    std::mutex lock;
    std::unordered_map<std::string, bool> verdicts;
};

SyntacticMemo& syntactic_memo() {
    static SyntacticMemo memo;
    return memo;
}

bool ask_spot(const std::string& key) {
    const std::optional<Formula> joint = Formula::try_parse(key);
    if (!joint.has_value() || joint->kind() != Formula::Kind::Implies) {
        return false;
    }
    const auto children = joint->binary_children();
    if (!children.has_value()) {
        return false;
    }
    return spot_rules::syntactic_implication(children->first.to_string(),
                                             children->second.to_string())
        .value_or(false);
}

// The interned slot keys. A key outlives every slot list it is read from, so
// the requirement-pair memos may hold views of it.
const std::string& intern(std::string key) {
    static std::mutex lock;
    static std::unordered_set<std::string> keys;
    const std::scoped_lock guard(lock);
    return *keys.insert(std::move(key)).first;
}

template <std::size_t N>
std::vector<OrderedSlot> slots_of(const Specification& spec,
                                  const std::array<SectionKind, N>& kinds) {
    const std::array<const Section*, 6> sections = sections_of(spec);
    std::vector<OrderedSlot> slots;
    for (const SectionKind kind : kinds) {
        for (const SectionEntry& entry :
             *sections[static_cast<std::size_t>(kind)]) {
            OrderedSlot slot;
            slot.m_section = kind;
            slot.m_formula = entry.m_formula;
            slot.m_removed = entry.m_removed;
            slot.m_key = &intern(std::string(section_name(kind)) + " " +
                                 entry.m_formula.to_string());
            slots.push_back(std::move(slot));
        }
    }
    return slots;
}

// The conjunction of the live formulae of @p slots in @p section, left-folded,
// or nothing where the section has none.
std::optional<Formula> live_conjunction(const std::vector<OrderedSlot>& slots,
                                        SectionKind section) {
    Formula::Builder out;
    for (const OrderedSlot& slot : slots) {
        if (slot.m_removed || slot.m_section != section) {
            continue;
        }
        out.push(slot.m_formula);
        if (out.size() == 2) {
            out.binary(Formula::Kind::And);
        }
    }
    if (out.size() == 0) {
        return std::nullopt;
    }
    return out.pop();
}

// The live conjunction of each section of one slot list, built the first time
// a target asks for it: every target of a section shares it, and building it
// per target cost time quadratic in the section.
class SectionConjunctions {
   public:
    explicit SectionConjunctions(const std::vector<OrderedSlot>& slots)
        : m_slots(slots) {}

    const std::optional<Formula>& of(SectionKind section) {
        std::optional<std::optional<Formula>>& built =
            m_built[static_cast<std::size_t>(section)];
        if (!built.has_value()) {
            built = live_conjunction(m_slots, section);
        }
        return *built;
    }

   private:
    const std::vector<OrderedSlot>& m_slots;
    // One per SectionKind; Guarantee is its last value.
    static constexpr std::size_t k_sections =
        static_cast<std::size_t>(SectionKind::Guarantee) + 1;
    std::array<std::optional<std::optional<Formula>>, k_sections> m_built;
};

// Whether the live entries of @p proving's section of @p target imply
// @p target's formula, @p target being an entry of the section that must be
// implied: by key, by one entry that @p implies proves (as @p entry_stronger
// says, the entry or @p target taking the stronger side), or by the
// conjunction of the section's live entries, which @p conjunctions holds.
bool section_proves(const OrderedSlot& target,
                    const std::vector<OrderedSlot>& proving,
                    SectionConjunctions& conjunctions,
                    const std::unordered_set<std::string>& proving_keys,
                    bool entry_stronger,
                    const RequirementImplication& implies) {
    if (proving_keys.count(*target.m_key) != 0) {
        return true;
    }
    const bool single = std::any_of(
        proving.begin(), proving.end(), [&](const OrderedSlot& slot) {
            return !slot.m_removed && slot.m_section == target.m_section &&
                   (entry_stronger ? implies(slot, target)
                                   : implies(target, slot));
        });
    if (single) {
        return true;
    }
    const std::optional<Formula>& conjunction =
        conjunctions.of(target.m_section);
    // An empty section is `true`, which proves only `true`.
    return conjunction.has_value()
               ? formula_implies_syntactically(*conjunction, target.m_formula)
               : is_atom_named(target.m_formula, "true");
}

}  // namespace

const char* section_name(SectionKind section) {
    switch (section) {
        case SectionKind::Initially:
            return "INITIALLY";
        case SectionKind::Preset:
            return "PRESET";
        case SectionKind::Require:
            return "REQUIRE";
        case SectionKind::Assume:
            return "ASSUME";
        case SectionKind::Assert:
            return "ASSERT";
        case SectionKind::Guarantee:
            return "GUARANTEE";
    }
    return "";
}

bool is_guarantee_section(SectionKind section) {
    return section == SectionKind::Preset || section == SectionKind::Assert ||
           section == SectionKind::Guarantee;
}

bool formula_implies_syntactically(const Formula& stronger,
                                   const Formula& weaker) {
    if (stronger == weaker || is_atom_named(weaker, "true") ||
        is_atom_named(stronger, "false")) {
        return true;
    }
    const std::string key = formula_key::renamed(
        Formula::make_binary(Formula::Kind::Implies, stronger, weaker)
            .to_string());
    SyntacticMemo& memo = syntactic_memo();
    {
        const std::scoped_lock guard(memo.lock);
        const auto found = memo.verdicts.find(key);
        if (found != memo.verdicts.end()) {
            return found->second;
        }
    }
    // Asked outside the memo's lock: spot_rules holds its own, and two threads
    // missing on one key both compute the same verdict.
    const bool proved = ask_spot(key);
    const std::scoped_lock guard(memo.lock);
    memo.verdicts.emplace(key, proved);
    return proved;
}

bool entry_implies(SectionKind section, const Formula& above,
                   const Formula& below) {
    return is_guarantee_section(section)
               ? formula_implies_syntactically(above, below)
               : formula_implies_syntactically(below, above);
}

bool operator==(const OrderedSlot& lhs, const OrderedSlot& rhs) {
    return lhs.m_section == rhs.m_section && lhs.m_removed == rhs.m_removed &&
           lhs.m_formula == rhs.m_formula;
}

std::vector<OrderedSlot> assumption_slots(const Specification& spec) {
    return slots_of(spec, std::array<SectionKind, 3>{SectionKind::Initially,
                                                     SectionKind::Require,
                                                     SectionKind::Assume});
}

std::vector<OrderedSlot> guarantee_slots(const Specification& spec) {
    return slots_of(spec, std::array<SectionKind, 3>{SectionKind::Preset,
                                                     SectionKind::Assert,
                                                     SectionKind::Guarantee});
}

bool requirement_implies(const OrderedSlot& stronger,
                         const OrderedSlot& weaker) {
    if (stronger.m_section != weaker.m_section) {
        return false;
    }
    if (stronger.m_key == weaker.m_key) {
        return true;
    }
    return entry_implies(stronger.m_section, stronger.m_formula,
                         weaker.m_formula);
}

std::unordered_set<std::string> live_lowerings(
    const std::vector<OrderedSlot>& slots) {
    std::unordered_set<std::string> keys;
    for (const OrderedSlot& slot : slots) {
        if (!slot.m_removed) {
            keys.insert(*slot.m_key);
        }
    }
    return keys;
}

bool spec_implies_by_rule(
    const Specification& from, const Specification& dest,
    const std::unordered_set<std::string>& from_guarantees,
    const std::unordered_set<std::string>& dest_assumptions,
    const RequirementImplication& implies) {
    if (from.m_semantics != dest.m_semantics ||
        from.m_inputs != dest.m_inputs || from.m_outputs != dest.m_outputs) {
        return false;
    }
    // A system section of `from` implies the same section of `dest`: each
    // live guarantee of `dest` is proved by `from`'s section, `from`'s entry
    // taking the stronger side of `implies`.
    const std::vector<OrderedSlot> from_system = guarantee_slots(from);
    const std::vector<OrderedSlot> dest_system = guarantee_slots(dest);
    SectionConjunctions from_conjunctions(from_system);
    const bool system = std::all_of(
        dest_system.begin(), dest_system.end(), [&](const OrderedSlot& slot) {
            return slot.m_removed ||
                   section_proves(slot, from_system, from_conjunctions,
                                  from_guarantees, true, implies);
        });
    if (!system) {
        return false;
    }
    // An environment section of `dest` implies the same section of `from`:
    // each live assumption of `from` is proved by `dest`'s section. Under
    // requirement_implies an environment entry is the stronger side when its
    // formula is the weaker, so `from`'s entry takes the stronger side.
    const std::vector<OrderedSlot> from_environment = assumption_slots(from);
    const std::vector<OrderedSlot> dest_environment = assumption_slots(dest);
    SectionConjunctions dest_conjunctions(dest_environment);
    return std::all_of(from_environment.begin(), from_environment.end(),
                       [&](const OrderedSlot& slot) {
                           return slot.m_removed ||
                                  section_proves(
                                      slot, dest_environment, dest_conjunctions,
                                      dest_assumptions, false, implies);
                       });
}

bool spec_implies_by_rule(const Specification& stronger,
                          const Specification& weaker) {
    return spec_implies_by_rule(
        stronger, weaker, live_lowerings(guarantee_slots(stronger)),
        live_lowerings(assumption_slots(weaker)),
        [](const OrderedSlot& lhs, const OrderedSlot& rhs) {
            return requirement_implies(lhs, rhs);
        });
}

MoveOrder classify_move(const Specification& parent,
                        const Specification& child) {
    const bool stronger = spec_implies_by_rule(child, parent);
    const bool weaker = spec_implies_by_rule(parent, child);
    if (stronger && weaker) {
        return MoveOrder::Equal;
    }
    if (stronger) {
        return MoveOrder::Stronger;
    }
    if (weaker) {
        return MoveOrder::Weaker;
    }
    return MoveOrder::Incomparable;
}

}  // namespace tlsf
