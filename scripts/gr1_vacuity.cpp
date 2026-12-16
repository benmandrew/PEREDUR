// Assumption vacuity of Spectra files, decided by PEREDUR's own checks.
//
//     gr1-vacuity FILE.spectra
//
// Prints one line: path, verdict (yes, no or undecided), reason,
// tab-separated. A file the reader refuses prints `unreadable` and the
// reader's message. One file per process: the checker caches an undecided
// answer, and a cache hit would not show in the counts below.
// scripts/gr1_screen.py runs it on every GR(1) tool repair and original file.
// Out of `all`: `cmake --build build-release --target gr1-vacuity`.
//
// Each file is read as the `ltl` driver reads it (tlsf::parse_document, the
// native Spectra reader, which groups the parts of a PREV-split constraint
// under SectionEntry::m_group). The verdict is PEREDUR's:
// tlsf_has_valid_guarantee (a live guarantee-side conjunct, or group, valid
// on its own) or tlsf_has_guarantee_valid_under_assumptions (one valid in its
// context in the strict lowering), in that order. The first covers the
// conjuncts with an empty context that the second skips, so together they
// ask def:repair's vacuity question of every conjunct.
//
// Both checks read a query that times out as "not valid". The harness counts
// the checker's timeouts and unresolved weak operators around the two calls:
// a file found not vacuous with any such query is `undecided`.
//
// Solvers: start_offline_solvers with black_timeout 120 s and SPOT given the
// same budget, as PEREDUR's offline drivers do with --timeout 120. Each query
// asks SPOT first and escalates to black when SPOT gives no answer.

#include <chrono>
#include <exception>
#include <iostream>
#include <string>

#include "driver_support.hpp"
#include "runner/black.hpp"
#include "tlsf/document.hpp"
#include "tlsf/filter.hpp"
#include "tlsf/specification.hpp"

namespace {

std::size_t undecided_count() {
    return SatisfiabilityChecker::n_timeouts +
           SatisfiabilityChecker::n_weak_operator_unresolved.load();
}

std::string one_line(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\t') {
            c = ' ';
        }
    }
    return text.substr(0, 300);
}

}  // namespace

int main(int argc, const char* const argv[]) {
    if (argc != 2) {
        std::cerr << "usage: " << argv[0] << " FILE.spectra\n";
        return 2;
    }
    const std::string path = argv[1];
    tlsf::Specification spec;
    try {
        // Read before the solvers start, as the `ltl` driver reads.
        spec = tlsf::parse_document(
            read_file_or_throw(path, "cannot read file", false), path);
    } catch (const std::exception& exc) {
        std::cout << path << "\tunreadable\t" << one_line(exc.what())
                  << std::endl;
        return 0;
    }
    OfflineSolvers solvers;
    solvers.black_timeout = std::chrono::seconds{120};
    solvers.whole_spec_queries = true;
    solvers.parallel = 1;
    SatisfiabilityChecker& checker = start_offline_solvers(solvers);
    std::string verdict = "no";
    std::string reason;
    if (tlsf_has_valid_guarantee(spec, checker)) {
        verdict = "yes";
        reason = "a guarantee-side conjunct is valid on its own";
    } else if (tlsf_has_guarantee_valid_under_assumptions(spec, checker)) {
        verdict = "yes";
        reason = "a guarantee-side conjunct is valid under its assumptions";
    } else if (undecided_count() > 0) {
        verdict = "undecided";
        reason = std::to_string(undecided_count()) +
                 " vacuity queries undecided";
    }
    std::cout << path << "\t" << verdict << "\t" << reason << std::endl;
    return 0;
}
