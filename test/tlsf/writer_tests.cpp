#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "test_registry.hpp"
#include "test_support.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

constexpr std::string_view k_test_suite = "tlsf_writer";

// parse(write(parse(text))) must equal parse(text) under operator==.
void expect_round_trip(const std::string& text, const std::string& label) {
    const tlsf::Specification original = tlsf::parse(text);
    const tlsf::Specification reparsed = tlsf::parse(tlsf::write(original));
    expect(reparsed == original, "round-trip: " + label);
}

TEST(test_round_trips) {
    expect_round_trip(
        "INFO { TITLE: \"Arbiter\"; DESCRIPTION: \"d\";\n"
        "       SEMANTICS: Mealy,standard; TARGET: Mealy; }\n"
        "MAIN { INPUTS { req; } OUTPUTS { grant; }\n"
        "       ASSUME { G F req; }\n"
        "       GUARANTEE { G (req -> F grant); } }",
        "arbiter");

    expect_round_trip(
        "INFO { SEMANTICS: Moore,strict; }\n"
        "MAIN { INPUTS { a; b; } OUTPUTS { c; d; }\n"
        "       INITIALLY { !a; }\n"
        "       PRESET { d; }\n"
        "       REQUIRE { a -> b; }\n"
        "       ASSERT { c; }\n"
        "       GUARANTEE { X[2] c; F[0..2] d; } }",
        "all sections + bounded expansion");

    expect_round_trip(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { } OUTPUTS { p; } GUARANTEE { (p) U (p); } }",
        "until operator and empty inputs");
}

TEST(test_write_structure) {
    const tlsf::Specification spec = tlsf::parse(
        "INFO { TITLE: \"T\"; SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { r; } OUTPUTS { g; }\n"
        "       ASSUME { r; } GUARANTEE { g; } }");
    const std::string out = tlsf::write(spec);
    expect(out.find("INFO {") != std::string::npos, "write: has INFO block");
    expect(out.find("MAIN {") != std::string::npos, "write: has MAIN block");
    expect(out.find("INPUTS {") != std::string::npos, "write: has INPUTS");
    expect(out.find("OUTPUTS {") != std::string::npos, "write: has OUTPUTS");
    expect(out.find("ASSUME {") != std::string::npos, "write: has ASSUME");
    expect(out.find("GUARANTEE {") != std::string::npos,
           "write: has GUARANTEE");
    // Absent sections are omitted.
    expect(out.find("PRESET") == std::string::npos,
           "write: omits empty sections");
    expect(out.find("TITLE:") != std::string::npos, "write: emits title");
}

TEST(test_write_changes) {
    const tlsf::Specification original = tlsf::parse(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { req; } OUTPUTS { grant; }\n"
        "       GUARANTEE { G (req -> X grant); G (grant -> X !grant); } }");
    expect(tlsf::write_changes(original, original).empty(),
           "changes: a specification changes nothing against itself");

    // One guarantee rewritten and an assumption added. The untouched guarantee
    // is not listed, and the old formula comes before its replacement.
    const tlsf::Specification repair = tlsf::parse(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { req; } OUTPUTS { grant; }\n"
        "       ASSUME { G F !req; }\n"
        "       GUARANTEE { G (req -> F grant); G (grant -> X !grant); } }");
    const tlsf::Specification rewritten = tlsf::parse(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { req; } OUTPUTS { grant; }\n"
        "       GUARANTEE { G (req -> X grant); G (req -> F grant); } }");
    const std::string changes = tlsf::write_changes(original, repair);
    const std::string added = tlsf::write_changes(original, rewritten);
    expect(changes.rfind("  ASSUME + ", 0) == 0,
           "changes: an added assumption is listed first, as an addition");
    const std::size_t dropped = changes.find("  GUARANTEE - ");
    const std::size_t replaced = changes.find("  GUARANTEE + ");
    expect(dropped != std::string::npos && replaced != std::string::npos &&
               dropped < replaced,
           "changes: a rewritten guarantee is a removal then an addition");
    expect(std::count(changes.begin(), changes.end(), '\n') == 3,
           "changes: the untouched guarantee is not listed");
    expect(
        changes.substr(replaced) == added.substr(added.find("  GUARANTEE + ")),
        "changes: the same new formula prints the same way");

    // A deleted slot reads as a removal, and its absence after a round trip
    // through text reads the same.
    tlsf::Specification deleted = original;
    deleted.m_guarantee[0].m_removed = true;
    const std::string removal = tlsf::write_changes(original, deleted);
    expect(removal.rfind("  GUARANTEE - ", 0) == 0 &&
               std::count(removal.begin(), removal.end(), '\n') == 1,
           "changes: a deleted guarantee is one removal line");
    expect(tlsf::write_changes(original, tlsf::parse(tlsf::write(deleted))) ==
               removal,
           "changes: a repair read back from text lists the same lines");
}

TEST(test_semantics_written) {
    const tlsf::Specification spec = tlsf::parse(
        "INFO { SEMANTICS: Moore,strict; }\nMAIN { GUARANTEE { g; } }");
    const std::string out = tlsf::write(spec);
    expect(out.find("Moore,Strict") != std::string::npos,
           "write: strict Moore semantics rendered");
    expect(tlsf::parse(out).m_semantics == tlsf::Semantics::MooreStrict,
           "write: semantics survives round-trip");
}

// A Moore specification targeting a Mealy machine keeps that TARGET: Owl, for
// one, converts the game only when SEMANTICS and TARGET differ.
TEST(test_target_written) {
    const tlsf::Specification spec = tlsf::parse(
        "INFO { SEMANTICS: Moore; TARGET: Mealy; }\nMAIN { GUARANTEE { g; } }");
    const std::string out = tlsf::write(spec);
    expect(out.find("TARGET:      Mealy") != std::string::npos,
           "write: source TARGET kept");
    expect(tlsf::parse(out).m_target == "Mealy",
           "write: TARGET survives round-trip");
}

// Written output must follow the TLSF grammar: INFO entries carry no `;`
// terminator, and boolean connectives use the doubled `&&`/`||`.
TEST(test_write_conformance) {
    const tlsf::Specification spec = tlsf::parse(
        "INFO { TITLE: \"T\"; SEMANTICS: Mealy; }\n"
        "MAIN { OUTPUTS { a; b; } GUARANTEE { a & b; } }");
    const std::string out = tlsf::write(spec);
    expect(out.find("Mealy;") == std::string::npos,
           "write: INFO entries are not ';'-terminated");
    expect(out.find("&&") != std::string::npos,
           "write: conjunction uses the doubled && form");
    expect(tlsf::parse(out) == spec, "write: conformant output round-trips");
}

// One row per slot: sections in declaration order, indices in order within
// each, a deleted conjunct kept at its index and flagged, and the formula
// printed as write() prints it.
TEST(test_write_slots) {
    tlsf::Specification spec = tlsf::parse(
        "INFO { SEMANTICS: Mealy; }\n"
        "MAIN { INPUTS { a; b; } OUTPUTS { c; d; }\n"
        "       INITIALLY { !a; }\n"
        "       ASSUME { a; }\n"
        "       GUARANTEE { c; c & d; d; } }");
    spec.m_guarantee[1].m_removed = true;
    expect(tlsf::write_slots(spec) ==
               "section\tindex\tremoved\tformula\n"
               "INITIALLY\t0\t0\t!(a)\n"
               "ASSUME\t0\t0\ta\n"
               "GUARANTEE\t0\t0\tc\n"
               "GUARANTEE\t1\t1\t(c) && (d)\n"
               "GUARANTEE\t2\t0\td\n",
           "slots: every conjunct by section and index, tombstones included, "
           "got:\n" +
               tlsf::write_slots(spec));

    expect(tlsf::write_slots(tlsf::parse("INFO { SEMANTICS: Mealy; }\n"
                                         "MAIN { OUTPUTS { c; } }")) ==
               "section\tindex\tremoved\tformula\n",
           "slots: a specification with no conjuncts is the header alone");
}

}  // namespace
