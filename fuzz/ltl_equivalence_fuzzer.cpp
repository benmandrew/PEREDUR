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

#include "fretish_check.hpp"
#include "fuzz_support.hpp"
#include "requirement.hpp"
#include "runner/formaliser.hpp"

namespace {

using fuzz::ByteConsumer;
using fuzz::generate_formula;

// Bounds tick counts to keep the bounded-operator expansions (both
// requirement_to_ltl's X-chains and the CLI's F[a,b]/G[a,b] forms) small.
constexpr std::size_t kMaxTicks = 8;
constexpr int kMaxFormulaDepth = 8;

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
            return fuzz::k_atoms[0];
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

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 4) {
        return 0;
    }
    ByteConsumer bytes(data, size);
    // Sizes from an A/B on av2 with full-length inputs: past depth 8 and odds
    // of 1 in 5, exec/s fell by 30% or more for no more features.
    bytes.draw_atom_count(2, 10);
    bytes.set_stop_odds(5, 5);
    // The structure is drawn before the formulae. Reading past the input
    // yields 0, so the other order spends a short input on formulae and
    // leaves almost every case Global and `immediately`.
    const Scope scope = generate_scope(bytes);
    const Timing tim = generate_timing(bytes);
    const ConditionType condition_type =
        bytes.next(2) == 0 ? ConditionType::Continual : ConditionType::Trigger;
    const std::string condition_str = generate_formula(bytes, kMaxFormulaDepth);
    const std::string response_str = generate_formula(bytes, kMaxFormulaDepth);

    fretish_check::check(Requirement(Formula(condition_str),
                                     Formula(response_str), tim, condition_type,
                                     /*weakenable=*/true,
                                     /*removed=*/false, scope));
    return 0;
}
