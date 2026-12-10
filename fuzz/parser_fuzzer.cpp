// libFuzzer target for the parsers that read text from outside PEREDUR. The
// first byte picks one; the rest is its input:
//
//   0  Formula::try_parse, the formula parser every front end shares
//   1  tlsf::parse, basic-format TLSF
//   2  psp::parse_specification, the `.psp` format
//   3  parse_specification_json, the FRETISH specification format
//   4  spectra::read, the `.spectra` format, whose output must also survive
//      the TLSF writer and parser unchanged but for its locks, which TLSF
//      has no syntax for
//
// A parser may reject its input only with the exception its header documents.
// Anything else, a sanitizer report included, aborts. An input that parses must
// also survive a round trip through the matching writer: the TLSF and PSP
// writers document `parse(write(s)) == s`, the FRETISH JSON writer is what
// `repair_N.json` holds, and Formula's printed form must print itself.
//
// No outside tool runs, so this goes at in-process speed. The deep-formula
// stack overflows of #276 are its kind of bug: run with a large -max_len,
// since the default 4096 bytes nests a formula only about 2000 deep.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "fuzz_check.hpp"
#include "prop_formula.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "serialisation.hpp"
#include "spectra/reader.hpp"
#include "tlsf/parser.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

[[noreturn]] void fail(const char* key, const char* what,
                       const std::string& input, const std::string& detail) {
    fuzz::fail(key, std::string(what) + "\n  input:  " + input +
                        "\n  detail: " + detail + "\n");
}

// Formula's constructor asserts on a string it cannot read; try_parse is the
// entry point for one from outside, and the one the loaders screen with.
void formula_case(const std::string& text) {
    const std::optional<Formula> parsed = Formula::try_parse(text);
    if (!parsed) {
        return;
    }
    const std::string printed = parsed->to_string();
    const std::optional<Formula> reparsed = Formula::try_parse(printed);
    if (!reparsed) {
        fail("formula-reparse", "Formula rejects its own printed form", text,
             printed);
    }
    const std::string reprinted = reparsed->to_string();
    if (reprinted != printed) {
        fail("formula-reprint", "Formula's printed form does not print itself",
             text, printed + " reprints as " + reprinted);
    }
}

void tlsf_case(const std::string& text) {
    tlsf::Specification spec;
    try {
        spec = tlsf::parse(text);
    } catch (const std::invalid_argument&) {
        return;
    }
    const std::string written = tlsf::write(spec);
    try {
        if (!(tlsf::parse(written) == spec)) {
            fail("tlsf-round-trip", "tlsf::parse(write(s)) != s", text,
                 written);
        }
    } catch (const std::invalid_argument& exc) {
        fail("tlsf-reread", "tlsf::parse rejects tlsf::write's output", text,
             written + "\n" + exc.what());
    }
}

void psp_case(const std::string& text) {
    psp::Specification spec;
    try {
        spec = psp::parse_specification(text);
    } catch (const std::invalid_argument&) {
        return;
    }
    const std::string written = psp::write_specification(spec);
    try {
        if (!(psp::parse_specification(written) == spec)) {
            fail("psp-round-trip",
                 "psp::parse_specification(write_specification(s)) != s", text,
                 written);
        }
    } catch (const std::invalid_argument& exc) {
        fail("psp-reread",
             "psp::parse_specification rejects write_specification's output",
             text, written + "\n" + exc.what());
    }
}

// The reader's output goes through the writer as a repair does, and must come
// back as it went in, locks aside. This is where the reader and the TLSF
// parser have to agree: on atom names, `X` chains and the constants.
void spectra_case(const std::string& text) {
    tlsf::Specification spec;
    try {
        spec = spectra::read(text, "fuzz").m_spec;
    } catch (const std::invalid_argument&) {
        return;
    }
    for (tlsf::Section* section :
         {&spec.m_initially, &spec.m_preset, &spec.m_require, &spec.m_assume,
          &spec.m_assert, &spec.m_guarantee}) {
        for (tlsf::SectionEntry& entry : *section) {
            entry.m_locked = false;
        }
    }
    const std::string written = tlsf::write(spec);
    try {
        if (!(tlsf::parse(written) == spec)) {
            fail("spectra-round-trip",
                 "tlsf::parse(write(spectra::read(s))) != spectra::read(s)",
                 text, written);
        }
    } catch (const std::invalid_argument& exc) {
        fail("spectra-reread", "tlsf::parse rejects the reader's output", text,
             written + "\n" + exc.what());
    }
}

// parse_specification_json documents nlohmann::json::exception for a document
// that validates but does not deserialise, and load_specification turns that
// into a clean error, so it counts as a rejection here.
void fretish_case(const std::string& text) {
    Specification spec;
    try {
        spec = parse_specification_json(text);
    } catch (const std::invalid_argument&) {
        return;
    } catch (const nlohmann::json::exception&) {
        return;
    }
    // to_json strips the prefix the loader added, so the spec goes in as it is
    // held in memory. Stripping here as well would strip twice and turn a
    // user's `iap_true` into the constant `true`.
    const std::string written = nlohmann::json(spec).dump();
    try {
        if (!(parse_specification_json(written) == spec)) {
            fail("fretish-round-trip",
                 "FRETISH JSON round trip changed the specification", text,
                 written);
        }
    } catch (const std::exception& exc) {
        fail("fretish-reread", "parse_specification_json rejects its own JSON",
             text, written + "\n" + exc.what());
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 1) {
        return 0;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
    return fuzz::run([&] {
        switch (data[0] % 5) {
            case 0:
                formula_case(text);
                break;
            case 1:
                tlsf_case(text);
                break;
            case 2:
                psp_case(text);
                break;
            case 4:
                spectra_case(text);
                break;
            default:
                fretish_case(text);
                break;
        }
    });
}
