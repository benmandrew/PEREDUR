// libFuzzer differential target for requirement_to_ltl(). For a generated
// Requirement it checks that the lowering PEREDUR uses is equivalent, under
// ltlfilt, to the LTL the vendored FRET formaliser derives from the same
// requirement's FRETish text. A mismatch means the lowering has drifted from
// FRET's semantics for some input shape, so it aborts and libFuzzer keeps the
// input.
//
// Build: needs a clang++ with libFuzzer support on PATH (see
// fuzz/CMakeLists.txt, gated behind -DPEREDUR_FUZZ=ON). Each input spawns an
// ltlfilt process, and the formaliser's node process is reused across inputs
// through global_formaliser(), so this runs orders of magnitude slower than a
// typical libFuzzer target.

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>

#include "fuzz_support.hpp"
#include "requirement.hpp"
#include "runner/formaliser.hpp"

namespace {

using fuzz::ByteConsumer;
using fuzz::generate_formula;

// Bounds tick counts to keep the bounded-operator expansions (both
// requirement_to_ltl's X-chains and the CLI's F[a,b]/G[a,b] forms) small.
constexpr std::size_t kMaxTicks = 5;
constexpr int kMaxFormulaDepth = 2;

// The bare mode no generated formula mentions.
constexpr const char* kFreshMode = "m";

Timing generate_timing(ByteConsumer& bytes) {
    switch (bytes.next(9)) {
        case 0:
            return timing::immediately();
        case 1:
            return timing::next_timepoint();
        case 2:
            return timing::within_ticks(bytes.next(kMaxTicks + 1));
        case 3:
            return timing::for_ticks(bytes.next(kMaxTicks + 1));
        case 4:
            return timing::after_ticks(bytes.next(kMaxTicks + 1));
        case 5:
            return timing::eventually();
        case 6:
            return timing::always();
        case 7:
            return timing::until(
                Formula(generate_formula(bytes, kMaxFormulaDepth)));
        default:
            return timing::before(
                Formula(generate_formula(bytes, kMaxFormulaDepth)));
    }
}

// The mode is a fresh atom, one the condition, response and stop also draw
// from, or a formula over those atoms (#271), so a lowering that confused the
// mode with the formulae around it would show. A formula that canonicalises to
// a bare name or a constant falls back to the fresh atom: `true` is a bare
// name to is_bare_mode, and no FRET mode is called that. Neither bare name may
// be a FRET keyword: a mode called `mode` makes every scoped sentence a parse
// error.
std::string generate_mode(ByteConsumer& bytes) {
    switch (bytes.next(3)) {
        case 0:
            return kFreshMode;
        case 1:
            return "p";
        default: {
            const std::string mode =
                canonical_mode(generate_formula(bytes, kMaxFormulaDepth));
            return is_bare_mode(mode) ? kFreshMode : mode;
        }
    }
}

Scope generate_scope(ByteConsumer& bytes) {
    const std::string mode = generate_mode(bytes);
    switch (bytes.next(8)) {
        case 0:
            return Scope{};
        case 1:
            return Scope{ScopeKind::In, mode};
        case 2:
            return Scope{ScopeKind::NotIn, mode};
        case 3:
            return Scope{ScopeKind::Before, mode};
        case 4:
            return Scope{ScopeKind::After, mode};
        case 5:
            return Scope{ScopeKind::OnlyIn, mode};
        case 6:
            return Scope{ScopeKind::OnlyBefore, mode};
        default:
            return Scope{ScopeKind::OnlyAfter, mode};
    }
}

bool is_identifier_char(char chr) {
    return std::isalnum(static_cast<unsigned char>(chr)) != 0 || chr == '_';
}

enum class Verdict : std::uint8_t {
    Equivalent,
    Mismatch,
    Rejected,
    Inconclusive
};

const char* verdict_name(Verdict verdict) {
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
Verdict compare_ltl(const std::string& lhs, const std::string& rhs) {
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
std::size_t operand_end(const std::string& ltl, std::size_t pos) {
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

std::string fold_empty_ranges(std::string ltl) {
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

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 4) {
        return 0;
    }
    ByteConsumer bytes(data, size);
    // The structure is drawn before the formulae. Reading past the input
    // yields 0, so the other order spends a short input on formulae and
    // leaves almost every case Global and `immediately`.
    const Scope scope = generate_scope(bytes);
    const Timing tim = generate_timing(bytes);
    const ConditionType condition_type =
        bytes.next(2) == 0 ? ConditionType::Continual : ConditionType::Trigger;
    const std::string condition_str = generate_formula(bytes, kMaxFormulaDepth);
    const std::string response_str = generate_formula(bytes, kMaxFormulaDepth);

    const Requirement req(Formula(condition_str), Formula(response_str), tim,
                          condition_type, /*weakenable=*/true,
                          /*removed=*/false, scope);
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
        std::cerr << verdict_name(verdict) << ":\n"
                  << "  condition:       " << condition_str << "\n"
                  << "  response:        " << response_str << "\n"
                  << "  scope:           " << ::to_string(scope) << "\n"
                  << "  timing/type:     " << ::to_string(tim) << " / "
                  << (condition_type == ConditionType::Trigger ? "Trigger"
                                                               : "Continual")
                  << "\n"
                  << "  FRETish:         " << fretish << "\n"
                  << "  PEREDUR LTL:     " << req.m_ltl << "\n"
                  << "  CLI LTL:         " << cli_ltl << "\n";
        std::abort();
    }
    return 0;
}
