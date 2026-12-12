// The faults of the SYNTECH seeded corpus (spectra::seeded_edits): every
// fault class occurs, an initial guarantee draws only system variables, a
// pattern call is edited sideways alone, the encoding the reader locks is
// never touched, every edit stays GR(1), and a mutant spliced into the
// source reads as the same edit made on the parsed file. The assumption
// edits (spectra::assumption_edits) are checked the same way, with their
// classes, their pools and their relation.

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "spectra/ast.hpp"
#include "spectra/edits.hpp"
#include "spectra/reader.hpp"
#include "spectra/seeding.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

constexpr std::string_view k_test_suite = "spectra_seeding";

using spectra::SeededEdit;
using tlsf::SeedRelation;

// A three-value enumeration, so the reader adds locked domain constraints on
// the system side, and a monitor, whose constraints it also locks.
constexpr const char* k_spec = R"(import "DwyerPatterns.spectra"
module seeding

type Mode = {IDLE, BUSY, DONE};

env boolean req;
env boolean cancel;
env Mode m;
sys boolean grant;
sys boolean ack;
sys Mode s;
sys Mode t;
sys Int(0..2) level;

define busy := s = BUSY;

monitor boolean seen {
  !seen;
  G next(seen) <-> (seen | req);
}

/* Assumptions. */
asm ini !req;
asm G cancel -> next(!req);

gar start: ini !grant & s = IDLE;
gar G req -> next(grant | ack); // a response
gar G (req & cancel) -> !next(ack);
gar GF busy;
gar G level != 2;
gar G pRespondsToS(req, grant);
)";

std::set<std::string> classes_of(const std::vector<SeededEdit>& edits) {
    std::set<std::string> out;
    for (const SeededEdit& edit : edits) {
        out.insert(edit.m_edit);
    }
    return out;
}

bool has(const std::vector<SeededEdit>& edits, const std::string& klass,
         const std::string& after) {
    return std::any_of(edits.begin(), edits.end(), [&](const SeededEdit& edit) {
        return edit.m_edit == klass && edit.m_after == after;
    });
}

std::vector<SeededEdit> of_slot(const std::vector<SeededEdit>& edits,
                                std::size_t slot) {
    std::vector<SeededEdit> out;
    for (const SeededEdit& edit : edits) {
        if (!edit.m_drop && edit.m_slot == slot) {
            out.push_back(edit);
        }
    }
    return out;
}

std::string read_example(const std::string& name) {
    const std::string path = std::string(PEREDUR_EXAMPLES_DIR) +
                             "/spectra-syntech/SYNTECH17/all_realizable/" +
                             name + ".spectra";
    const std::ifstream input(path);
    if (!input) {
        fail("cannot read " + path);
    }
    std::stringstream text;
    text << input.rdbuf();
    return text.str();
}

// Every locked entry of @p reading, section by section, as text.
std::vector<std::string> locked_entries(const spectra::Reading& reading) {
    std::vector<std::string> out;
    for (const tlsf::Section* section : tlsf::sections_of(reading.m_spec)) {
        for (const tlsf::SectionEntry& entry : *section) {
            if (entry.m_locked) {
                out.push_back(entry.m_formula.to_string());
            }
        }
    }
    return out;
}

// Every fault of @p text made on the parsed file, in seeded_edits' order.
std::vector<spectra::internal::AstEdit> ast_edits(
    const spectra::internal::File& file) {
    std::vector<spectra::internal::AstEdit> out;
    std::vector<std::size_t> assumptions;
    for (std::size_t i = 0; i < file.m_constraints.size(); ++i) {
        if (file.m_constraints[i].m_assumption) {
            assumptions.push_back(i);
            continue;
        }
        for (spectra::internal::AstEdit& edit :
             spectra::internal::guarantee_ast_edits(file, i)) {
            out.push_back(std::move(edit));
        }
    }
    for (const std::size_t index : assumptions) {
        spectra::internal::AstEdit drop;
        drop.m_constraint = index;
        drop.m_edit = "drop-assumption";
        drop.m_drop = true;
        out.push_back(drop);
    }
    return out;
}

// Four assumptions of different shapes, and two env and one sys enumeration
// of one type, so that the pool rule shows.
constexpr const char* k_asm_spec = R"(module assume

type Mode = {IDLE, BUSY, DONE};

env boolean req;
env boolean cancel;
env Mode m;
env Mode n;
sys boolean grant;
sys boolean ack;
sys Mode s;

// Assumptions.
asm start: ini !req & m = IDLE;
asm G (req & cancel) -> next(!req | cancel);
asm G grant -> next(m != BUSY);
asm GF req | cancel;

gar G req -> next(grant);
gar GF grant | s = BUSY;
)";

// Every fault of every assumption of @p text, slot by slot.
std::vector<SeededEdit> all_assumption_edits(const std::string& text) {
    std::vector<SeededEdit> out;
    for (std::size_t slot = 0; slot < spectra::assumption_count(text); ++slot) {
        for (SeededEdit& edit : spectra::assumption_edits(text, slot)) {
            out.push_back(std::move(edit));
        }
    }
    return out;
}

// Every assumption fault of @p file made on the parsed file, in
// all_assumption_edits' order.
std::vector<spectra::internal::AstEdit> assumption_ast_edits(
    const spectra::internal::File& file) {
    std::vector<spectra::internal::AstEdit> out;
    for (std::size_t i = 0; i < file.m_constraints.size(); ++i) {
        if (!file.m_constraints[i].m_assumption) {
            continue;
        }
        for (spectra::internal::AstEdit& edit :
             spectra::internal::assumption_ast_edits(file, i)) {
            out.push_back(std::move(edit));
        }
        spectra::internal::AstEdit drop;
        drop.m_constraint = i;
        drop.m_edit = "drop-assumption";
        drop.m_drop = true;
        out.push_back(drop);
    }
    return out;
}

const std::vector<std::string>& vendored_bases() {
    static const std::vector<std::string> k_bases = {
        "SimpleVehicle_VehicleSpec_21", "roboticarm_Robot_225",
        "ParkingModule_ParkingSpec_168"};
    return k_bases;
}

TEST(test_every_fault_class_occurs) {
    const std::vector<SeededEdit> edits = spectra::seeded_edits(k_spec);
    const std::set<std::string> expected = {
        "drop-disjunct", "drop-antecedent",     "narrow-literal",
        "drop-conjunct", "widen-literal",       "flip-literal",
        "swap-signal",   "reverse-implication", "change-value",
        "drop-next",     "justice-to-safety",   "drop-assumption"};
    expect(classes_of(edits) == expected,
           "classes: every class occurs, and no other");
    expect(spectra::guarantee_count(k_spec) == 6, "classes: six guarantees");
    const std::string response = "G (req -> next((grant | ack)))";
    expect(has(edits, "drop-antecedent", "G next((grant | ack))"),
           "classes: drop-antecedent");
    expect(has(edits, "reverse-implication", "G (next((grant | ack)) -> req)"),
           "classes: reverse-implication");
    expect(has(edits, "drop-disjunct", "G (req -> next(ack))"),
           "classes: drop-disjunct under next");
    expect(has(edits, "drop-next", "G (req -> (grant | ack))"),
           "classes: drop-next");
    expect(has(edits, "narrow-literal",
               "G (req -> next(((grant & cancel) | ack)))"),
           "classes: narrow-literal over an env variable in a safety gar");
    expect(has(edits, "swap-signal", "G (req -> next((ack | ack)))"),
           "classes: swap-signal between system Booleans");
    expect(has(edits, "drop-conjunct", "G (req -> !next(ack))"),
           "classes: drop-conjunct in an antecedent");
    expect(has(edits, "widen-literal",
               "G (((req | grant) & cancel) -> !next(ack))"),
           "classes: widen-literal in an antecedent");
    expect(has(edits, "justice-to-safety", "G busy"),
           "classes: justice-to-safety");
    expect(has(edits, "flip-literal", "GF !busy"),
           "classes: flip-literal on a define");
    expect(has(edits, "change-value", "G (level != 1)") &&
               has(edits, "flip-literal", "G (level = 2)"),
           "classes: change-value and flip-literal on an Int comparison");
    expect(has(edits, "change-value", "(!grant & (s = DONE))") &&
               has(edits, "swap-signal", "(!grant & (t = IDLE))"),
           "classes: change-value and swap-signal on an enum comparison");
    for (const SeededEdit& edit : edits) {
        if (edit.m_before == response) {
            expect(edit.m_slot == 1, "classes: slots count guarantees");
        }
        const bool stronger = edit.m_relation == SeedRelation::Stronger;
        const bool polar = edit.m_edit == "drop-disjunct" ||
                           edit.m_edit == "drop-antecedent" ||
                           edit.m_edit == "narrow-literal" ||
                           edit.m_edit == "drop-conjunct" ||
                           edit.m_edit == "widen-literal" ||
                           edit.m_edit == "justice-to-safety" ||
                           edit.m_edit == "drop-assumption";
        expect(stronger == polar,
               "classes: " + edit.m_edit + " has its relation");
    }
}

TEST(test_initial_guarantee_draws_system_variables) {
    const std::vector<SeededEdit> edits =
        of_slot(spectra::seeded_edits(k_spec), 0);
    expect(!edits.empty() && edits.front().m_name == "start",
           "initial: the slot is the labelled ini gar");
    for (const SeededEdit& edit : edits) {
        expect(edit.m_after.find("req") == std::string::npos &&
                   edit.m_after.find("cancel") == std::string::npos &&
                   edit.m_after.find("(m ") == std::string::npos &&
                   edit.m_after.find("next") == std::string::npos,
               "initial: no env variable and no next in " + edit.m_after);
    }
}

TEST(test_pattern_call_is_edited_sideways_only) {
    const std::vector<SeededEdit> edits =
        of_slot(spectra::seeded_edits(k_spec), 5);
    expect(!edits.empty(), "pattern: its arguments are edited");
    for (const SeededEdit& edit : edits) {
        expect(edit.m_relation == SeedRelation::Sideways &&
                   edit.m_after.rfind("G pRespondsToS(", 0) == 0,
               "pattern: a sideways edit of the arguments: " + edit.m_after);
    }
    expect(has(edits, "flip-literal", "G pRespondsToS(!req, grant)"),
           "pattern: an argument flipped");
}

TEST(test_kind_words_are_kept) {
    for (const SeededEdit& edit : spectra::seeded_edits(k_spec)) {
        if (edit.m_drop || edit.m_edit == "justice-to-safety") {
            continue;
        }
        const auto kind = [](const std::string& body) {
            return body.substr(0, body.find(' '));
        };
        const bool initial = edit.m_before.rfind("G ", 0) != 0 &&
                             edit.m_before.rfind("GF ", 0) != 0;
        expect(initial ? edit.m_after.rfind("G ", 0) != 0
                       : kind(edit.m_after) == kind(edit.m_before),
               "kinds: no temporal operator changes: " + edit.m_after);
    }
}

TEST(test_locked_entries_are_untouched) {
    const std::vector<std::string> locked =
        locked_entries(spectra::read(k_spec, "base"));
    expect(locked.size() >= 4, "locked: domain and monitor entries exist");
    for (const SeededEdit& edit : spectra::seeded_edits(k_spec)) {
        const std::string mutant = spectra::apply_seeded_edit(k_spec, edit);
        expect(locked_entries(spectra::read(mutant, "base")) == locked,
               "locked: unchanged by " + edit.m_edit + " " + edit.m_after);
    }
}

TEST(test_splice_keeps_the_rest_of_the_file) {
    const std::vector<SeededEdit> edits = spectra::seeded_edits(k_spec);
    for (const SeededEdit& edit : edits) {
        const std::string mutant = spectra::apply_seeded_edit(k_spec, edit);
        expect(mutant.find("/* Assumptions. */") != std::string::npos &&
                   mutant.find("import \"DwyerPatterns.spectra\"") == 0,
               "splice: comments and imports are kept");
        if (edit.m_drop) {
            expect(spectra::assumption_drops(mutant).size() == 1,
                   "splice: the assumption is gone");
        } else {
            expect(spectra::guarantee_count(mutant) == 6 &&
                       mutant.find(edit.m_after + ";") != std::string::npos,
                   "splice: the edited body is in place");
        }
    }
    SeededEdit stale = edits.front();
    stale.m_before = "G stale";
    bool refused = false;
    try {
        spectra::apply_seeded_edit(k_spec, stale);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    expect(refused, "splice: an edit of another constraint is refused");
}

TEST(test_every_edit_stays_gr1) {
    std::vector<std::string> texts = {k_spec};
    for (const std::string& name : vendored_bases()) {
        texts.push_back(read_example(name));
    }
    // Its pattern calls read `next`, so they are not GR(1) bodies; the
    // edits of every other guarantee must still be.
    texts.push_back(read_example("SimpleVehicle_VehicleSpec_202"));
    for (const std::string& text : texts) {
        const spectra::internal::File file =
            spectra::internal::parse_file(text);
        for (const spectra::internal::AstEdit& edit : ast_edits(file)) {
            const spectra::internal::KindedExpr& before =
                file.m_constraints[edit.m_constraint].m_body;
            expect(edit.m_drop || !spectra::internal::is_gr1(before) ||
                       spectra::internal::is_gr1(edit.m_body),
                   "gr1: " + edit.m_edit + " keeps its constraint GR(1)");
        }
    }
}

TEST(test_spliced_mutants_read_as_the_edit_in_memory) {
    for (const std::string& name : vendored_bases()) {
        const std::string text = read_example(name);
        const spectra::internal::File file =
            spectra::internal::parse_file(text);
        const std::vector<SeededEdit> edits = spectra::seeded_edits(text);
        const std::vector<spectra::internal::AstEdit> in_memory =
            ast_edits(file);
        expect(edits.size() == in_memory.size() && !edits.empty(),
               "round trip: " + name + " lists the same faults");
        for (std::size_t k = 0; k < edits.size(); ++k) {
            expect(edits[k].m_edit == in_memory[k].m_edit,
                   "round trip: the same order");
            const std::string spliced = tlsf::write(
                spectra::read(spectra::apply_seeded_edit(text, edits[k]), name)
                    .m_spec);
            const std::string made = tlsf::write(
                spectra::internal::read_parsed(
                    spectra::internal::apply_ast_edit(file, in_memory[k]), name)
                    .m_spec);
            expect(spliced == made, "round trip: " + name + " " +
                                        edits[k].m_edit + " " +
                                        edits[k].m_after);
        }
    }
}

TEST(test_assumption_classes) {
    const std::vector<SeededEdit> edits = all_assumption_edits(k_asm_spec);
    expect(spectra::assumption_count(k_asm_spec) == 4,
           "assumption: four assumptions");
    const std::set<std::string> expected = {
        "drop-conjunct", "widen-literal", "narrow-literal",
        "flip-literal",  "swap-signal",   "reverse-implication",
        "change-value",  "drop-next",     "drop-assumption"};
    expect(classes_of(edits) == expected,
           "assumption: the weakening and sideways classes, and no other");
    expect(has(edits, "drop-conjunct", "!req") &&
               has(edits, "drop-conjunct", "(m = IDLE)"),
           "assumption: drop-conjunct at the root");
    expect(has(edits, "widen-literal", "((!req | cancel) & (m = IDLE))"),
           "assumption: widen-literal at the root");
    expect(has(edits, "narrow-literal",
               "G (((req & m = IDLE) & cancel) -> next((!req | cancel)))") ||
               has(edits, "narrow-literal",
                   "G (((req & (m = IDLE)) & cancel) -> next((!req | "
                   "cancel)))"),
           "assumption: narrow-literal in an antecedent");
    expect(has(edits, "widen-literal", "GF ((req | !cancel) | cancel)"),
           "assumption: widen-literal in a justice assumption");
    expect(has(edits, "flip-literal", "(req & (m = IDLE))"),
           "assumption: flip-literal");
    expect(has(edits, "change-value", "(!req & (m = BUSY))"),
           "assumption: change-value");
    expect(has(edits, "reverse-implication",
               "G (next((!req | cancel)) -> (req & cancel))"),
           "assumption: reverse-implication");
    expect(has(edits, "drop-next", "G ((req & cancel) -> (!req | cancel))"),
           "assumption: drop-next");
    expect(has(edits, "drop-assumption", ""), "assumption: its drop");
    for (const SeededEdit& edit : edits) {
        expect(edit.m_assumption, "assumption: marked as an assumption edit");
        const bool stronger = edit.m_relation == SeedRelation::Stronger;
        const bool weakening =
            edit.m_edit == "drop-conjunct" || edit.m_edit == "widen-literal" ||
            edit.m_edit == "narrow-literal" || edit.m_edit == "drop-assumption";
        expect(stronger == weakening,
               "assumption: " + edit.m_edit +
                   " relates the mutant to the base: " + edit.m_after);
    }
}

TEST(test_assumption_leaves_out_strengthening_classes) {
    for (const SeededEdit& edit : all_assumption_edits(k_asm_spec)) {
        expect(edit.m_edit != "drop-disjunct" &&
                   edit.m_edit != "drop-antecedent" &&
                   edit.m_edit != "justice-to-safety",
               "excluded: " + edit.m_edit + " strengthens the assumption");
        const bool root_positive = edit.m_slot == 0 || edit.m_slot == 3;
        expect(
            !root_positive || edit.m_edit != "narrow-literal",
            "excluded: narrow-literal at positive position: " + edit.m_after);
        const bool justice = edit.m_before.rfind("GF ", 0) == 0;
        expect(!justice || edit.m_drop || edit.m_after.rfind("GF ", 0) == 0,
               "excluded: a justice assumption keeps its kind");
    }
}

TEST(test_assumption_pool_rule) {
    const std::vector<SeededEdit> edits = all_assumption_edits(k_asm_spec);
    for (const SeededEdit& edit : edits) {
        if (edit.m_drop) {
            continue;
        }
        if (edit.m_slot == 0) {
            expect(
                edit.m_after.find("grant") == std::string::npos &&
                    edit.m_after.find("ack") == std::string::npos &&
                    edit.m_after.find("(s ") == std::string::npos &&
                    edit.m_after.find("next") == std::string::npos,
                "pool: an initial assumption reads env alone: " + edit.m_after);
        }
        expect(edit.m_after.find("next((s ") == std::string::npos &&
                   edit.m_after.find("next(grant") == std::string::npos &&
                   edit.m_after.find("next(ack") == std::string::npos,
               "pool: no system variable under next: " + edit.m_after);
        expect(edit.m_after.find("ack") == std::string::npos ||
                   edit.m_edit == "swap-signal",
               "pool: no system literal added: " + edit.m_after);
    }
    expect(has(edits, "swap-signal", "G (ack -> next((m != BUSY)))"),
           "pool: a system variable in the current state swaps within sys");
    expect(has(edits, "swap-signal", "G (grant -> next((n != BUSY)))"),
           "pool: an env variable under next swaps within env");
    expect(!has(edits, "swap-signal", "G (grant -> next((s != BUSY)))"),
           "pool: never a system variable under next");
    expect(has(edits, "swap-signal", "(!req & (n = IDLE))"),
           "pool: an env enumeration swaps in an initial assumption");
    expect(has(edits, "narrow-literal",
               "G ((grant & (m = IDLE)) -> next((m != BUSY)))"),
           "pool: m of narrow-literal is an env literal");
}

TEST(test_assumption_edits_splice_in_place) {
    for (const SeededEdit& edit : all_assumption_edits(k_asm_spec)) {
        const std::string mutant = spectra::apply_seeded_edit(k_asm_spec, edit);
        expect(
            mutant.find("// Assumptions.") != std::string::npos &&
                mutant.find("gar G req -> next(grant);") != std::string::npos &&
                mutant.find("gar GF grant | s = BUSY;") != std::string::npos,
            "asm splice: comments and guarantees are kept as written");
        expect(spectra::guarantee_count(mutant) == 2,
               "asm splice: the guarantees are kept");
        if (edit.m_drop) {
            expect(spectra::assumption_count(mutant) == 3,
                   "asm splice: the assumption is gone");
            continue;
        }
        expect(spectra::assumption_count(mutant) == 4 &&
                   mutant.find(edit.m_after + ";") != std::string::npos,
               "asm splice: the edited body is in place: " + edit.m_after);
        if (edit.m_slot == 0) {
            expect(mutant.find("asm start: " + edit.m_after + ";") !=
                       std::string::npos,
                   "asm splice: the label is kept");
        }
    }
    // A drop takes its slot out of the draw: the next step reads a file
    // without it.
    const std::vector<SeededEdit> last =
        spectra::assumption_edits(k_asm_spec, 3);
    const std::string dropped =
        spectra::apply_seeded_edit(k_asm_spec, last.back());
    expect(last.back().m_drop && spectra::assumption_count(dropped) == 3,
           "asm splice: the drop is the slot's last fault");
    for (const SeededEdit& edit : all_assumption_edits(dropped)) {
        expect(edit.m_before != last.back().m_before,
               "asm splice: a dropped assumption is never edited");
    }
}

TEST(test_assumption_edits_stay_gr1_and_readable) {
    std::vector<std::string> texts = {k_spec, k_asm_spec};
    for (const std::string& name : vendored_bases()) {
        texts.push_back(read_example(name));
    }
    texts.push_back(read_example("SimpleVehicle_VehicleSpec_202"));
    for (const std::string& text : texts) {
        const spectra::internal::File file =
            spectra::internal::parse_file(text);
        for (const spectra::internal::AstEdit& edit :
             assumption_ast_edits(file)) {
            if (edit.m_drop) {
                continue;
            }
            const spectra::internal::KindedExpr& before =
                file.m_constraints[edit.m_constraint].m_body;
            expect(!spectra::internal::is_gr1(before) ||
                       spectra::internal::is_gr1(edit.m_body),
                   "asm gr1: " + edit.m_edit + " keeps its nesting of next");
            expect(spectra::internal::adds_no_forbidden_read(file, before,
                                                             edit.m_body),
                   "asm gr1: " + edit.m_edit +
                       " reads no system variable an assumption may not");
            expect(!spectra::internal::forbidden_assumption_reads(file, before)
                           .empty() ||
                       spectra::internal::forbidden_assumption_reads(
                           file, edit.m_body)
                           .empty(),
                   "asm gr1: " + edit.m_edit +
                       " keeps a legal assumption "
                       "legal");
            expect(edit.m_body.m_kind == before.m_kind,
                   "asm gr1: " + edit.m_edit + " keeps the kind");
        }
        for (const SeededEdit& edit : all_assumption_edits(text)) {
            spectra::read(spectra::apply_seeded_edit(text, edit), "base");
        }
    }
}

TEST(test_spliced_assumption_edits_read_as_the_edit_in_memory) {
    for (const std::string& name : vendored_bases()) {
        const std::string text = read_example(name);
        const spectra::internal::File file =
            spectra::internal::parse_file(text);
        const std::vector<SeededEdit> edits = all_assumption_edits(text);
        const std::vector<spectra::internal::AstEdit> in_memory =
            assumption_ast_edits(file);
        expect(edits.size() == in_memory.size() &&
                   edits.size() > spectra::assumption_count(text),
               "asm round trip: " + name + " lists the same faults");
        for (std::size_t k = 0; k < edits.size(); ++k) {
            expect(edits[k].m_edit == in_memory[k].m_edit,
                   "asm round trip: the same order");
            const std::string spliced = tlsf::write(
                spectra::read(spectra::apply_seeded_edit(text, edits[k]), name)
                    .m_spec);
            const std::string made = tlsf::write(
                spectra::internal::read_parsed(
                    spectra::internal::apply_ast_edit(file, in_memory[k]), name)
                    .m_spec);
            expect(spliced == made, "asm round trip: " + name + " " +
                                        edits[k].m_edit + " " +
                                        edits[k].m_after);
        }
    }
}

}  // namespace
