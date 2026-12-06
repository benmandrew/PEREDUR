#include "guarantee_parts.hpp"

#include <cassert>
#include <cstddef>
#include <utility>
#include <vector>

#include "prop_formula.hpp"
#include "tlsf/mucs.hpp"
#include "tlsf/specification.hpp"

namespace tlsf {

namespace {

// Section ids for the guarantee (system) side, in the order the MUC extractor
// enumerates them. Kept in step with guarantee_side_candidates in mucs.cpp.
constexpr std::size_t k_preset = 1;
constexpr std::size_t k_assert = 4;
constexpr std::size_t k_guarantee = 5;

// Walked on an explicit stack, left part before right, since a wide
// conjunction is a chain as deep as it is wide. The stack holds views of
// @p formula, each under a G or not, so a part is copied out once, when it is
// emitted; taking the operands apart as formulae copied the rest of the chain
// at every level, O(n * d).
void split_into(const Formula& formula, std::vector<Formula>& out) {
    // A view, and whether the part it stands for is G over it.
    struct Pending {
        Formula::Subtree m_node;
        bool m_globally = false;
    };
    std::vector<Pending> pending{{formula.root(), false}};
    // Pushes the two halves so that the left one comes off first.
    const auto push_halves = [&pending](const Formula::Subtree& conjunction,
                                        bool globally) {
        pending.push_back({conjunction.right(), globally});
        pending.push_back({conjunction.left(), globally});
    };
    while (!pending.empty()) {
        const Pending current = pending.back();
        pending.pop_back();
        const Formula::Subtree& node = current.m_node;
        if (!current.m_globally && node.kind() == Formula::Kind::And) {
            push_halves(node, false);
            continue;
        }
        // G distributes over conjunction, so this rewrite preserves the
        // language. It is the one that matters in practice: a TLSF GUARANTEE
        // is commonly a single G over a wide conjunction.
        if (current.m_globally && node.kind() == Formula::Kind::And) {
            push_halves(node, true);
            continue;
        }
        if (!current.m_globally && node.kind() == Formula::Kind::Globally &&
            node.child().kind() == Formula::Kind::And) {
            push_halves(node.child(), true);
            continue;
        }
        out.push_back(
            current.m_globally
                ? Formula::make_unary(Formula::Kind::Globally, node.formula())
                : node.formula());
    }
}

// Deleted conjuncts contribute no parts: the MRS walk grades what the
// specification still asks the system to do, and they ask nothing.
void append_section(const Section& section, std::size_t section_id,
                    std::vector<CoreFormula>& out) {
    for (const Formula& formula : live_formulae(section)) {
        std::vector<Formula> parts;
        split_into(formula, parts);
        for (Formula& part : parts) {
            out.push_back({section_id, std::move(part)});
        }
    }
}

}  // namespace

std::vector<CoreFormula> split_guarantee_parts(const Specification& spec) {
    std::vector<CoreFormula> parts;
    parts.reserve(spec.m_preset.size() + spec.m_assert.size() +
                  spec.m_guarantee.size());
    append_section(spec.m_preset, k_preset, parts);
    append_section(spec.m_assert, k_assert, parts);
    append_section(spec.m_guarantee, k_guarantee, parts);
    return parts;
}

Specification build_part_subset(const Specification& spec,
                                const std::vector<CoreFormula>& parts,
                                const std::vector<std::size_t>& indices) {
    Specification subset;
    subset.m_title = spec.m_title;
    subset.m_description = spec.m_description;
    // Strict semantics lowers ASSERT under a weak until rather than a G, so a
    // subset lowered as standard asks a different question.
    subset.m_semantics = spec.m_semantics;
    subset.m_inputs = spec.m_inputs;
    subset.m_outputs = spec.m_outputs;
    // The environment side is carried over whole. Relaxing an assumption can
    // only make synthesis harder, so it never belongs in a subset walk asking
    // what the system can still achieve -- the same reason the MUC extractor
    // holds it fixed.
    subset.m_initially = spec.m_initially;
    subset.m_require = spec.m_require;
    subset.m_assume = spec.m_assume;
    for (const std::size_t index : indices) {
        assert(index < parts.size());
        const CoreFormula& part = parts[index];
        switch (part.section_id) {
            case k_preset:
                subset.m_preset.emplace_back(part.formula);
                break;
            case k_assert:
                subset.m_assert.emplace_back(part.formula);
                break;
            default:
                subset.m_guarantee.emplace_back(part.formula);
                break;
        }
    }
    return subset;
}

}  // namespace tlsf
