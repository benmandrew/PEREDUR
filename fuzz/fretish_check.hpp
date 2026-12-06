// The check behind ltl_equivalence_fuzzer and fretish_sweep: PEREDUR's
// lowering of a requirement, requirement_to_ltl(), must be equivalent to the
// LTL the vendored FRET formaliser derives from the requirement's FRETish
// text. A mismatch, a sentence FRET rejects, or a comparison Spot cannot
// decide prints the case and aborts.
#pragma once

#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>

#include "fuzz_check.hpp"
#include "fuzz_support.hpp"
#include "requirement.hpp"
#include "runner/formaliser.hpp"

namespace fretish_check {

inline bool is_identifier_char(char chr) {
    return std::isalnum(static_cast<unsigned char>(chr)) != 0 || chr == '_';
}

enum class Verdict : std::uint8_t {
    Equivalent,
    Mismatch,
    Rejected,
    Inconclusive
};

inline const char* verdict_name(Verdict verdict) {
    switch (verdict) {
        case Verdict::Equivalent:
            return "LTL equivalent";
        case Verdict::Mismatch:
            return "LTL equivalence mismatch";
        case Verdict::Rejected:
            return "FRET CLI rejected the generated FRETish";
        default:
            return "ltlfilt could not decide the equivalence";
    }
}

// ltl_equivalent() folds an undecided call into "equivalent", which suits a
// caller that must not stall on a false mismatch. Here that fold would be a
// silent skip, so the check reports an undecided call as such.
inline Verdict compare_ltl(const std::string& lhs, const std::string& rhs) {
    switch (fuzz::decide_valid("(" + lhs + ") <-> (" + rhs + ")")) {
        case fuzz::Decision::Valid:
            return Verdict::Equivalent;
        case fuzz::Decision::Invalid:
            return Verdict::Mismatch;
        default:
            return Verdict::Inconclusive;
    }
}

// A zero-tick bounded timing under a non-Global scope makes FRET print the
// empty range `F[0,-1] φ`, which SPOT will not parse. No timepoint lies in
// [0,-1], so that term is false, and likewise `G[0,-1] φ` is true. Folding them
// here lets those rows be compared instead of skipped. The operand is either a
// parenthesised group or a bare atom, the only shapes FRET's fully
// parenthesised output takes.
// Returns the index one past the operand that starts at or after `pos`.
inline std::size_t operand_end(const std::string& ltl, std::size_t pos) {
    while (pos < ltl.size() && ltl[pos] == ' ') {
        ++pos;
    }
    if (pos < ltl.size() && ltl[pos] == '(') {
        int nesting = 0;
        do {
            if (ltl[pos] == '(') {
                ++nesting;
            } else if (ltl[pos] == ')') {
                --nesting;
            }
            ++pos;
        } while (pos < ltl.size() && nesting > 0);
        return pos;
    }
    while (pos < ltl.size() && is_identifier_char(ltl[pos])) {
        ++pos;
    }
    return pos;
}

inline std::string fold_empty_ranges(std::string ltl) {
    const std::array<std::pair<std::string, std::string>, 2> folds = {
        {{"F[0,-1]", "(false)"}, {"G[0,-1]", "(true)"}}};
    for (const auto& [range, value] : folds) {
        std::size_t start = 0;
        while ((start = ltl.find(range, start)) != std::string::npos) {
            const std::size_t end = operand_end(ltl, start + range.size());
            ltl.replace(start, end - start, value);
        }
    }
    return ltl;
}

// Checks `req` against FRET, and aborts with the case printed when the two
// lowerings are not shown equivalent.
inline void check(const Requirement& req) {
    const std::string fretish = req.to_string();
    const std::string cli_ltl = global_formaliser().formalise(fretish);
    // Every generated sentence is one PEREDUR itself would emit, so a CLI
    // rejection is a to_string() bug and an inconclusive ltlfilt call is a
    // comparison that never happened. Both abort: skipping them once hid every
    // scoped requirement from this target.
    const Verdict verdict =
        cli_ltl.empty() ? Verdict::Rejected
                        : compare_ltl(req.m_ltl, fold_empty_ranges(cli_ltl));
    if (verdict != Verdict::Equivalent) {
        std::ostringstream report;
        report << verdict_name(verdict) << ":\n"
               << "  condition:       " << req.m_condition.to_string() << "\n"
               << "  response:        " << req.m_response.to_string() << "\n"
               << "  scope:           " << ::to_string(req.m_scope) << "\n"
               << "  timing/type:     " << ::to_string(req.m_timing) << " / "
               << (req.m_condition_type == ConditionType::Trigger ? "Trigger"
                                                                  : "Continual")
               << "\n"
               << "  FRETish:         " << fretish << "\n"
               << "  PEREDUR LTL:     " << req.m_ltl << "\n"
               << "  CLI LTL:         " << cli_ltl << "\n";
        fuzz::fail(fuzz::key_from(verdict_name(verdict)), report.str());
    }
}

}  // namespace fretish_check
