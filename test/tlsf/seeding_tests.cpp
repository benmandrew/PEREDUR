// The faults of the TLSF seeded corpus (tlsf::seeded_edits): each one called
// stronger implies its conjunct to SPOT, every fault class occurs, an initial
// condition draws only its own side's signals, and a node under a
// biconditional takes only the sideways classes.

#include <cstddef>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ltl_oracle.hpp"
#include "prop_formula.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/seeding.hpp"
#include "tlsf/specification.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_seeding";

using tlsf::SectionKind;
using tlsf::SeededEdit;
using tlsf::SeedRelation;

// One conjunct for each rule: an eventuality under an implication, a
// conjunction and a next in an antecedent, a disjunction in a consequent,
// weak and strong untils, an always in an antecedent and a biconditional.
constexpr const char* k_spec = R"(INFO {
  TITLE: "seeding"
  DESCRIPTION: "every fault class"
  SEMANTICS: Mealy
  TARGET: Mealy
}
MAIN {
  INPUTS { r; c; }
  OUTPUTS { g; h; }
  INITIALLY { !r; }
  PRESET { !g; }
  ASSUME { G F !r; }
  GUARANTEE {
    G (r -> F g);
    G ((X r && c) -> (g || h));
    g W r;
    G ((r U c) -> h);
    G ((G c) -> F h);
    G (c <-> h);
  }
}
)";

tlsf::Specification base() { return tlsf::parse(k_spec); }

const tlsf::Section& section(const tlsf::Specification& spec,
                             SectionKind kind) {
    return *tlsf::sections_of(spec)[static_cast<std::size_t>(kind)];
}

TEST(tlsf_seeded_stronger_edits_imply_their_conjunct) {
    const tlsf::Specification spec = base();
    std::vector<Implication> queries;
    std::vector<std::string> labels;
    for (const SeededEdit& edit : tlsf::seeded_edits(spec)) {
        if (edit.m_relation != SeedRelation::Stronger || edit.m_drop) {
            continue;
        }
        const Formula& before =
            section(spec, edit.m_section)[edit.m_index].m_formula;
        queries.push_back({edit.m_formula.to_string(), before.to_string()});
        labels.push_back(edit.m_edit + ": " + edit.m_formula.to_string());
    }
    expect(!queries.empty(), "some fault is stronger by polarity");
    const std::vector<bool> holds = ltl_implications(queries);
    for (std::size_t k = 0; k < holds.size(); ++k) {
        expect(holds[k],
               "a stronger fault does not imply its conjunct to "
               "SPOT: " +
                   labels[k]);
    }
}

TEST(tlsf_seeded_edits_cover_every_fault_class) {
    std::set<std::string> classes;
    for (const SeededEdit& edit : tlsf::seeded_edits(base())) {
        classes.insert(edit.m_edit);
    }
    for (const char* name :
         {"drop-disjunct", "drop-antecedent", "tighten-eventually",
          "eventually-to-always", "strong-until", "narrow-literal",
          "drop-conjunct", "always-to-eventually", "next-to-eventually",
          "weak-until", "widen-literal", "flip-literal", "swap-signal",
          "reverse-implication", "drop-assumption"}) {
        expect(classes.count(name) == 1,
               std::string("no seeded fault of class ") + name);
    }
}

TEST(tlsf_seeded_edits_keep_preset_to_outputs) {
    for (const SeededEdit& edit : tlsf::seeded_edits(base())) {
        if (edit.m_section != SectionKind::Preset) {
            continue;
        }
        const std::string text = edit.m_formula.to_string();
        expect(text.find('r') == std::string::npos &&
                   text.find('c') == std::string::npos,
               "a PRESET fault draws an input: " + text);
    }
}

TEST(tlsf_seeded_edits_under_iff_are_sideways) {
    const tlsf::Specification spec = base();
    std::size_t n_iff = 0;
    for (const SeededEdit& edit : tlsf::seeded_edits(spec)) {
        if (edit.m_section == SectionKind::Guarantee && edit.m_index == 5) {
            ++n_iff;
            expect(edit.m_relation == SeedRelation::Sideways,
                   "a fault under <-> is called stronger: " + edit.m_edit);
        }
    }
    expect(n_iff > 0, "the biconditional has sideways faults");
}

TEST(tlsf_seeded_edits_change_their_conjunct_once) {
    const tlsf::Specification spec = base();
    std::set<std::pair<std::size_t, std::string>> seen;
    for (const SeededEdit& edit : tlsf::seeded_edits(spec)) {
        if (edit.m_drop) {
            continue;
        }
        const Formula& before =
            section(spec, edit.m_section)[edit.m_index].m_formula;
        expect(!(edit.m_formula == before),
               "a fault leaves its conjunct unchanged: " + edit.m_edit);
        const std::size_t slot =
            (static_cast<std::size_t>(edit.m_section) * 100) + edit.m_index;
        expect(seen.insert({slot, edit.m_formula.to_string()}).second,
               "a fault repeats: " + edit.m_formula.to_string());
    }
}

TEST(tlsf_seeded_drop_tombstones_one_assumption) {
    const tlsf::Specification spec = base();
    std::size_t n_drops = 0;
    for (const SeededEdit& edit : tlsf::seeded_edits(spec)) {
        if (!edit.m_drop) {
            continue;
        }
        ++n_drops;
        const tlsf::Specification dropped = tlsf::apply_seeded_edit(spec, edit);
        expect(section(dropped, edit.m_section)[edit.m_index].m_removed,
               "drop-assumption leaves the conjunct live");
        expect(!tlsf::is_guarantee_section(edit.m_section),
               "drop-assumption drops a guarantee");
    }
    expect(n_drops == 2, "one drop for each live assumption-side conjunct, " +
                             std::to_string(n_drops));
}

TEST(tlsf_seeded_edits_skip_locked_conjuncts) {
    tlsf::Specification spec = base();
    for (tlsf::Section* sec : tlsf::mutable_sections_of(spec)) {
        for (tlsf::SectionEntry& entry : *sec) {
            entry.m_locked = true;
        }
    }
    expect(tlsf::seeded_edits(spec).empty(),
           "a locked conjunct has no seeded fault");
}

}  // namespace
