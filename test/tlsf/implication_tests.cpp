// The TLSF implication rule (src/tlsf/implication.cpp) and its order moves
// (src/tlsf/order_moves.cpp): the rule checked against the pair order with
// ltlfilt on sampled specifications, the section move shown sideways, and the
// climb steps checked on small specifications. The section table of the Lean
// proof, a standalone result about whole-formula implication that the
// mechanisms do not use, is read back and re-derived on real lowerings.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "config.hpp"
#include "genetic/climb.hpp"
#include "genetic/order_step.hpp"
#include "genetic/random_source.hpp"
#include "ltl_oracle.hpp"
#include "prop_formula.hpp"
#include "runner/black.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/mutation.hpp"
#include "tlsf/order_moves.hpp"
#include "tlsf/ordered_language.hpp"
#include "tlsf/specification.hpp"
#include "tlsf_fixtures.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_implication";

using tlsf::SectionKind;

// How a section move rewraps a conjunct, as the Lean table spells it.
enum class SectionWrap : std::uint8_t { None, Box, Unbox };

constexpr std::array<SectionKind, 6> k_sections{
    SectionKind::Initially, SectionKind::Preset, SectionKind::Require,
    SectionKind::Assume,    SectionKind::Assert, SectionKind::Guarantee};

const char* lean_section(SectionKind kind) {
    switch (kind) {
        case SectionKind::Initially:
            return "initially";
        case SectionKind::Preset:
            return "preset";
        case SectionKind::Require:
            return "require";
        case SectionKind::Assume:
            return "assume";
        case SectionKind::Assert:
            return "assert";
        case SectionKind::Guarantee:
            return "guarantee";
    }
    return "";
}

const char* lean_wrap(SectionWrap wrap) {
    switch (wrap) {
        case SectionWrap::None:
            return "none";
        case SectionWrap::Box:
            return "box";
        case SectionWrap::Unbox:
            return "unbox";
    }
    return "";
}

std::string tuple_of(SectionKind from, SectionKind dest, SectionWrap wrap) {
    return std::string("(.") + lean_section(from) + ", ." + lean_section(dest) +
           ", ." + lean_wrap(wrap) + ")";
}

// The tuples of the first list after @p marker, itself after @p def, in
// proofs/Tlsf/@p file, spaces and line breaks squeezed out of the source.
std::vector<std::string> lean_tuples(const std::string& file_name,
                                     const std::string& def,
                                     const std::string& marker) {
    std::ifstream file(std::string(PEREDUR_SOURCE_DIR) + "/proofs/Tlsf/" +
                       file_name);
    expect(file.good(), "proofs/Tlsf/" + file_name + " is readable");
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    const std::size_t at_def = text.find(def);
    expect(at_def != std::string::npos, file_name + " has " + def);
    const std::size_t start = text.find(marker, at_def);
    expect(start != std::string::npos, def + " has " + marker);
    const std::size_t open = text.find('[', start);
    const std::size_t close = text.find(']', open);
    std::string list = text.substr(open + 1, close - open - 1);
    list.erase(
        std::remove_if(list.begin(), list.end(),
                       [](char chr) { return chr == ' ' || chr == '\n'; }),
        list.end());
    std::vector<std::string> tuples;
    std::size_t pos = 0;
    while ((pos = list.find('(', pos)) != std::string::npos) {
        const std::size_t end = list.find(')', pos);
        tuples.push_back(list.substr(pos, end - pos + 1));
        pos = end + 1;
    }
    return tuples;
}

// The tuples of one arm of `edges` in Sections.lean.
std::vector<std::string> lean_edges(const std::string& arm) {
    return lean_tuples("Sections.lean", "def edges", "| ." + arm + " =>");
}

// `nonEdges` of Refute.lean under one semantics.
std::vector<std::string> lean_non_edges(bool strict) {
    std::vector<std::string> tuples =
        lean_tuples("Refute.lean", "def stdNonEdges", ":=");
    if (strict) {
        const std::vector<std::string> more =
            lean_tuples("Refute.lean", "def nonEdges", "| .strict =>");
        tuples.insert(tuples.end(), more.begin(), more.end());
    }
    return tuples;
}

std::string squeezed(std::string tuple) {
    tuple.erase(std::remove(tuple.begin(), tuple.end(), ' '), tuple.end());
    return tuple;
}

Formula ltl(const std::string& text) {
    const std::optional<Formula> formula = Formula::try_parse(text);
    expect(formula.has_value(), "parses: " + text);
    return formula.value_or(Formula("false"));
}

tlsf::Section& section(tlsf::Specification& spec, SectionKind kind) {
    return *tlsf::mutable_sections_of(spec)[static_cast<std::size_t>(kind)];
}

// A context over input `i` and output `o`: each section holds `false` where
// bit k of @p mask is set and is absent otherwise.
tlsf::Specification context(bool strict, unsigned mask) {
    tlsf::Specification spec;
    spec.m_semantics =
        strict ? tlsf::Semantics::MealyStrict : tlsf::Semantics::MealyStandard;
    spec.m_inputs = {"i"};
    spec.m_outputs = {"o"};
    for (std::size_t k = 0; k < k_sections.size(); ++k) {
        if ((mask & (1U << k)) != 0) {
            section(spec, k_sections[k]).emplace_back(Formula("false"));
        }
    }
    return spec;
}

// The formula a pair of sections may share: over the inputs for INITIALLY,
// over the outputs for PRESET, and over both elsewhere.
std::string shared_atom(SectionKind from, SectionKind dest) {
    if (from == SectionKind::Initially || dest == SectionKind::Initially) {
        return "i";
    }
    if (from == SectionKind::Preset || dest == SectionKind::Preset) {
        return "o";
    }
    return "i | o";
}

std::string wrapped(const std::string& body, bool box) {
    return box ? "G (" + body + ")" : body;
}

// The queries `ctx + from: src x  ->  ctx + dest: dst x` over every context.
std::vector<Implication> move_queries(bool strict, SectionKind from,
                                      SectionKind dest, SectionWrap wrap) {
    const std::string body = shared_atom(from, dest);
    const std::string src = wrapped(body, wrap == SectionWrap::Unbox);
    const std::string dst = wrapped(body, wrap == SectionWrap::Box);
    std::vector<Implication> queries;
    for (unsigned mask = 0; mask < (1U << k_sections.size()); ++mask) {
        tlsf::Specification lhs = context(strict, mask);
        tlsf::Specification rhs = lhs;
        section(lhs, from).emplace_back(ltl(src));
        section(rhs, dest).emplace_back(ltl(dst));
        queries.push_back({lhs.to_ltl(), rhs.to_ltl()});
    }
    return queries;
}

// Whether the Lean table under @p strict has the edge.
bool has_edge(bool strict, SectionKind from, SectionKind dest,
              SectionWrap wrap) {
    const std::vector<std::string> edges =
        lean_edges(strict ? "strict" : "standard");
    return std::find(edges.begin(), edges.end(),
                     squeezed(tuple_of(from, dest, wrap))) != edges.end();
}

// Whether the format lets @p wrap carry a conjunct from @p from to @p dest:
// no G formula may sit in INITIALLY or PRESET.
bool wrap_allowed(SectionKind from, SectionKind dest, SectionWrap wrap) {
    const auto initial = [](SectionKind kind) {
        return kind == SectionKind::Initially || kind == SectionKind::Preset;
    };
    if (wrap == SectionWrap::Box) {
        return !initial(dest);
    }
    if (wrap == SectionWrap::Unbox) {
        return !initial(from);
    }
    return true;
}

// One pair and wrap of tlsf_section_table_holds_in_spot, and where its
// queries sit in the batch.
struct MoveCase {
    bool strict = false;
    SectionKind from = SectionKind::Guarantee;
    SectionKind dest = SectionKind::Guarantee;
    SectionWrap wrap = SectionWrap::None;
    std::size_t first = 0;
    std::size_t count = 0;
};

// The cases and queries of every wrap the format allows from @p from to
// @p dest, two sections on one side.
void add_move_cases(bool strict, SectionKind from, SectionKind dest,
                    std::vector<MoveCase>& cases,
                    std::vector<Implication>& queries) {
    if (from == dest ||
        tlsf::is_guarantee_section(from) != tlsf::is_guarantee_section(dest)) {
        return;
    }
    for (const SectionWrap wrap :
         {SectionWrap::None, SectionWrap::Box, SectionWrap::Unbox}) {
        if (!wrap_allowed(from, dest, wrap)) {
            continue;
        }
        std::vector<Implication> part = move_queries(strict, from, dest, wrap);
        cases.push_back(
            {strict, from, dest, wrap, queries.size(), part.size()});
        queries.insert(queries.end(), part.begin(), part.end());
    }
}

// The conjunction of the live formulae of section @p kind of @p spec, as
// written with no G added, or `true` where it has none.
std::string section_conjunction(const tlsf::Specification& spec,
                                SectionKind kind) {
    std::string text;
    for (const tlsf::SectionEntry& entry :
         *tlsf::sections_of(spec)[static_cast<std::size_t>(kind)]) {
        if (entry.m_removed) {
            continue;
        }
        text +=
            (text.empty() ? "(" : " & (") + entry.m_formula.to_string() + ")";
    }
    return text.empty() ? "true" : text;
}

// @p spec section by section, for a failure message.
std::string describe(const tlsf::Specification& spec) {
    std::string text;
    for (const SectionKind kind : k_sections) {
        const std::string conjunction = section_conjunction(spec, kind);
        if (conjunction != "true") {
            text += std::string(tlsf::section_name(kind)) + " " + conjunction +
                    "; ";
        }
    }
    return text;
}

// The six queries that together say @p stronger is above @p weaker in the
// pair order: each system section of @p stronger implies the same section of
// @p weaker, and each environment section of @p weaker implies the same
// section of @p stronger.
void add_pair_order_queries(const tlsf::Specification& stronger,
                            const tlsf::Specification& weaker,
                            std::vector<Implication>& queries) {
    for (const SectionKind kind : k_sections) {
        const std::string lhs = section_conjunction(stronger, kind);
        const std::string rhs = section_conjunction(weaker, kind);
        if (tlsf::is_guarantee_section(kind)) {
            queries.push_back({lhs, rhs});
        } else {
            queries.push_back({rhs, lhs});
        }
    }
}

// The sampled formulae a section may hold.
std::vector<std::string> sample_bodies(SectionKind kind) {
    if (kind == SectionKind::Initially) {
        return {"i", "!i", "true"};
    }
    if (kind == SectionKind::Preset) {
        return {"o", "!o", "true"};
    }
    return {"i | o", "G o", "G (i & o)", "F o", "G F o", "G (i -> F o)", "X o"};
}

// Specifications over `i` and `o` with one section holding one or two
// sampled formulae and the others empty.
std::vector<tlsf::Specification> sample_specs() {
    std::vector<tlsf::Specification> specs;
    for (const SectionKind kind : k_sections) {
        const std::vector<std::string> bodies = sample_bodies(kind);
        for (std::size_t first = 0; first < bodies.size(); ++first) {
            for (std::size_t second = first; second < bodies.size(); ++second) {
                tlsf::Specification spec = context(false, 0);
                section(spec, kind).emplace_back(ltl(bodies[first]));
                if (second != first) {
                    section(spec, kind).emplace_back(ltl(bodies[second]));
                }
                specs.push_back(std::move(spec));
            }
        }
    }
    return specs;
}

}  // namespace

// Every edge of the Lean section table holds in every context, and every
// non-edge Refute.lean refutes fails in some context. This is a standalone
// result about whole-formula implication: the mechanisms do not use it, since
// the pair order relates no two sections. The other pairs follow from an edge
// and a within-section step (ASSUME x, say, is above ASSUME G x, which is
// above REQUIRE x), so they hold but are not in the table.
TEST(tlsf_section_table_holds_in_spot) {
    std::vector<MoveCase> cases;
    std::vector<Implication> queries;
    for (const bool strict : {false, true}) {
        for (const SectionKind from : k_sections) {
            for (const SectionKind dest : k_sections) {
                add_move_cases(strict, from, dest, cases, queries);
            }
        }
    }
    const std::vector<bool> holds = ltl_implications(queries);
    std::size_t n_edges = 0;
    std::size_t n_refuted = 0;
    for (const MoveCase& item : cases) {
        const auto first =
            holds.begin() + static_cast<std::ptrdiff_t>(item.first);
        const bool all =
            std::all_of(first, first + static_cast<std::ptrdiff_t>(item.count),
                        [](bool held) { return held; });
        const std::string name = std::string(item.strict ? "strict " : "") +
                                 tuple_of(item.from, item.dest, item.wrap);
        const std::vector<std::string> refuted = lean_non_edges(item.strict);
        if (has_edge(item.strict, item.from, item.dest, item.wrap)) {
            expect(all, "edge holds in every context: " + name);
            ++n_edges;
        } else if (std::find(refuted.begin(), refuted.end(),
                             squeezed(tuple_of(item.from, item.dest,
                                               item.wrap))) != refuted.end()) {
            expect(!all, "non-edge fails in some context: " + name);
            ++n_refuted;
        }
    }
    expect(n_edges == 10, "every edge of both tables was asked");
    expect(n_refuted == 30, "every refuted non-edge was asked");
}

// Each pair of sampled specifications the rule relates is related in the pair
// order: by tlsf_spec_implies under ImplicationOrder::Pair, and every section
// checked again by ltlfilt.
TEST(tlsf_rule_is_sound_for_the_pair_order) {
    const std::vector<tlsf::Specification> specs = sample_specs();
    SatisfiabilityChecker checker;
    std::vector<Implication> queries;
    std::vector<std::string> names;
    for (const tlsf::Specification& stronger : specs) {
        for (const tlsf::Specification& weaker : specs) {
            if (&stronger == &weaker ||
                !tlsf::spec_implies_by_rule(stronger, weaker)) {
                continue;
            }
            add_pair_order_queries(stronger, weaker, queries);
            names.push_back(describe(stronger) + " => " + describe(weaker));
            expect(tlsf_spec_implies(stronger, weaker, checker,
                                     ImplicationOrder::Pair)
                       .value_or(false),
                   "the pair order relates it: " + names.back());
        }
    }
    expect(names.size() > 200, "the samples relate a fair number of pairs");
    const std::vector<bool> holds = ltl_implications(queries);
    for (std::size_t k = 0; k < names.size(); ++k) {
        const auto first = holds.begin() + static_cast<std::ptrdiff_t>(6 * k);
        expect(std::all_of(first, first + 6, [](bool held) { return held; }),
               "the rule is sound: " + names[k]);
    }
}

TEST(tlsf_rule_lifts_a_section_conjunction) {
    const tlsf::Specification split = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSERT { o; i; }");
    const tlsf::Specification joined = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSERT { i & o; }");
    expect(tlsf::spec_implies_by_rule(split, joined),
           "ASSERT o; i is above ASSERT i & o, though no one entry is");
    const tlsf::Specification assume_joined = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSUME { i & o; }");
    const tlsf::Specification assume_split = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSUME { o; i; }");
    expect(tlsf::spec_implies_by_rule(assume_joined, assume_split),
           "ASSUME i & o is above ASSUME o; i, though no one entry is");
}

// Each guarantee of `dest` falls back to the conjunction of `from`'s section.
// Folding that conjunction again for every target made the check cubic in the
// section size.
TEST(tlsf_rule_builds_a_wide_section_conjunction_once) {
    constexpr std::size_t k_width = 2000;
    tlsf::Specification from;
    tlsf::Specification dest;
    from.m_outputs = dest.m_outputs = {"o"};
    for (std::size_t idx = 0; idx < k_width; ++idx) {
        from.m_guarantee.emplace_back(
            Formula::make_atom("p" + std::to_string(idx)));
        dest.m_guarantee.emplace_back(Formula::make_atom("true"));
    }
    const tlsf::RequirementImplication unproven = [](const tlsf::OrderedSlot&,
                                                     const tlsf::OrderedSlot&) {
        return false;
    };
    expect(tlsf::spec_implies_by_rule(
               from, dest, tlsf::live_lowerings(tlsf::guarantee_slots(from)),
               tlsf::live_lowerings(tlsf::assumption_slots(dest)), unproven),
           "a wide section proves each `true` through its conjunction");
}

TEST(tlsf_entry_implies_reads_polarity) {
    const Formula boxed = ltl("G o");
    const Formula both = ltl("G (i & o)");
    expect(tlsf::entry_implies(SectionKind::Guarantee, both, boxed),
           "a stronger guarantee is above a weaker one");
    expect(!tlsf::entry_implies(SectionKind::Guarantee, boxed, both),
           "a weaker guarantee is not above a stronger one");
    expect(tlsf::entry_implies(SectionKind::Assume, boxed, both),
           "a weaker assumption is above a stronger one");
    expect(!tlsf::entry_implies(SectionKind::Assume, both, boxed),
           "a stronger assumption is not above a weaker one");

    const tlsf::Specification spec = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSERT { o; }\n"
        "GUARANTEE { o; }");
    const std::vector<tlsf::OrderedSlot> slots = tlsf::guarantee_slots(spec);
    expect(slots.size() == 2, "two guarantee slots");
    expect(!tlsf::requirement_implies(slots[0], slots[1]) &&
               !tlsf::requirement_implies(slots[1], slots[0]),
           "one formula in two sections relates neither way");
}

// PRESET θ and GUARANTEE θ lower to equivalent formulae, but the pair order
// compares section by section, so it relates them neither way.
TEST(tlsf_preset_and_guarantee_are_unrelated) {
    const tlsf::Specification preset = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "PRESET { o; }");
    const tlsf::Specification guarantee = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "GUARANTEE { o; }");
    expect(!tlsf::spec_implies_by_rule(preset, guarantee),
           "PRESET o is not above GUARANTEE o");
    expect(!tlsf::spec_implies_by_rule(guarantee, preset),
           "GUARANTEE o is not above PRESET o");
    expect(tlsf::classify_move(preset, guarantee) == MoveOrder::Incomparable,
           "the move is sideways");
}

// Only specifications with the same SEMANTICS are comparable.
TEST(tlsf_rule_refuses_other_semantics) {
    const tlsf::Specification base = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSUME { G F i; }\n"
        "GUARANTEE { G F o; }");
    const std::array<tlsf::Semantics, 4> all{
        tlsf::Semantics::MealyStandard, tlsf::Semantics::MealyStrict,
        tlsf::Semantics::MooreStandard, tlsf::Semantics::MooreStrict};
    for (const tlsf::Semantics lhs : all) {
        for (const tlsf::Semantics rhs : all) {
            tlsf::Specification left = base;
            tlsf::Specification right = base;
            left.m_semantics = lhs;
            right.m_semantics = rhs;
            const MoveOrder order = tlsf::classify_move(left, right);
            if (lhs == rhs) {
                expect(order == MoveOrder::Equal, "one semantics: equal");
            } else {
                expect(order == MoveOrder::Incomparable,
                       "two semantics: incomparable");
            }
        }
    }
}

TEST(tlsf_section_moves_respect_the_format) {
    tlsf::Specification spec = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "ASSUME { G i; F i; i; }\n"
        "GUARANTEE { G o; o; i; }");
    const std::vector<tlsf::SectionMove> moves = tlsf::section_moves(spec);
    const auto has = [&moves](SectionKind from, std::size_t index,
                              SectionKind dest) {
        return std::any_of(
            moves.begin(), moves.end(), [&](const tlsf::SectionMove& move) {
                return move.m_from == from && move.m_index == index &&
                       move.m_to == dest;
            });
    };
    expect(has(SectionKind::Guarantee, 0, SectionKind::Assert),
           "GUARANTEE G o unboxes into ASSERT");
    expect(!has(SectionKind::Guarantee, 1, SectionKind::Assert),
           "GUARANTEE o has no G to take off");
    expect(has(SectionKind::Guarantee, 1, SectionKind::Preset),
           "GUARANTEE o is over the outputs, so it may enter PRESET");
    expect(!has(SectionKind::Guarantee, 2, SectionKind::Preset),
           "GUARANTEE i may not enter PRESET");
    expect(has(SectionKind::Assume, 0, SectionKind::Require),
           "ASSUME G i unboxes into REQUIRE");
    expect(has(SectionKind::Assume, 2, SectionKind::Initially),
           "ASSUME i may enter INITIALLY");
    expect(!has(SectionKind::Assume, 1, SectionKind::Initially),
           "ASSUME F i may not enter INITIALLY");

    const tlsf::Specification moved = tlsf::apply_section_move(
        spec, {SectionKind::Guarantee, 0, SectionKind::Assert});
    expect(moved.m_guarantee[0].m_removed, "the source is tombstoned");
    expect(moved.m_guarantee.size() == spec.m_guarantee.size(),
           "the source keeps its slot");
    expect(
        moved.m_assert.size() == 1 && moved.m_assert[0].m_formula == ltl("o"),
        "the target gains the unboxed formula");
    expect(tlsf::classify_move(spec, moved) == MoveOrder::Incomparable,
           "a section move is sideways in the pair order");
}

TEST(tlsf_section_move_arm_draws_only_when_asked) {
    const tlsf::Specification spec = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "GUARANTEE { G o; G F o; }");
    Config cfg;
    cfg.p_add_assumption = 0.0;
    cfg.p_remove_guarantee = 0.0;
    cfg.tlsf_p_section_move = 1.0;
    const std::vector<tlsf::SectionMove> moves = tlsf::section_moves(spec);
    for (std::size_t seed = 0; seed < 20; ++seed) {
        const RandomSource random_source = make_random_source_from_seed(seed);
        const tlsf::Specification mutated =
            tlsf_mutate(spec, random_source, cfg);
        const bool is_a_move = std::any_of(
            moves.begin(), moves.end(), [&](const tlsf::SectionMove& move) {
                return tlsf::apply_section_move(spec, move) == mutated;
            });
        expect(is_a_move, "at 1 the arm makes a section move");
    }
}

// Each kind of step undoes one edit and lands on the original, and no step
// undoes a section move.
TEST(tlsf_steps_towards_undo_each_edit) {
    const tlsf::Specification original = parse_main(
        "INPUTS { i; } OUTPUTS { o; }\n"
        "PRESET { o; }\n"
        "GUARANTEE { G (i -> o); G F o; }");
    const auto lands = [&original](const tlsf::Specification& current,
                                   StepKind kind) {
        const std::vector<tlsf::Step> steps =
            tlsf::steps_towards(current, original);
        return std::any_of(
            steps.begin(), steps.end(), [&](const tlsf::Step& step) {
                return step.m_kind == kind && step.m_result == original;
            });
    };

    const tlsf::Specification moved = tlsf::apply_section_move(
        original, {SectionKind::Preset, 0, SectionKind::Guarantee});
    const std::vector<tlsf::Step> from_moved =
        tlsf::steps_towards(moved, original);
    expect(std::none_of(from_moved.begin(), from_moved.end(),
                        [&](const tlsf::Step& step) {
                            return step.m_result == original;
                        }),
           "no step undoes a section move");

    tlsf::Specification removed = original;
    removed.m_guarantee[0].m_removed = true;
    expect(lands(removed, StepKind::Restore),
           "a tombstoned guarantee steps back to the original");

    tlsf::Specification assumed = original;
    assumed.m_assume.emplace_back(ltl("G F i"));
    expect(lands(assumed, StepKind::DropAssumption),
           "an appended assumption steps back to the original");

    tlsf::Specification weakened = original;
    weakened.m_guarantee[1].m_formula = ltl("F o");
    expect(lands(weakened, StepKind::Field),
           "a weakened formula steps back to the original");

    // The climb takes the steps one at a time, so a repair with all three
    // edits climbs back to the original when every step is accepted.
    tlsf::Specification all = original;
    all.m_guarantee[0].m_removed = true;
    all.m_guarantee[1].m_formula = ltl("F o");
    all.m_assume.emplace_back(ltl("G F i"));
    const ClimbPredicateT<tlsf::Specification> accepts =
        [](const tlsf::Specification&) { return true; };
    expect(climb(all, original, accepts, 0) == original,
           "the climb reaches the original");
}
