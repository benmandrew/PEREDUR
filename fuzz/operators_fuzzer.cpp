// libFuzzer target for the GA's variation operators: mutation, crossover and
// the proved steps of the order moves, on FRETISH, TLSF and PSP.
//
// The operators draw every choice from a RandomSource, which wraps a function.
// Here that function reads the fuzz input, so libFuzzer steers each draw; past
// the end of the input it falls back to an engine seeded from the input. Every
// oracle is a documented contract:
//
//   monotone_rewrite        Weaken gives a formula its parent implies,
//                           Strengthen one implying its parent (monotone.hpp)
//   directed slot mutation  a FRETISH or PSP requirement mutated with no free
//                           rewrite moves in the asked direction
//                           (mutate_requirement_tracked,
//                           psp::mutate_requirement)
//   offspring shape         mutation keeps every guarantee slot and appends at
//                           most one assumption (one TLSF conjunct); crossover
//                           keeps the first parent's shape; a tombstone is
//                           never erased or revived outside the gate's Restore
//                           step; a locked or fixed slot never changes
//   well-formed offspring   every live formula prints and reparses, draws its
//                           atoms from the specification's signals, is
//                           propositional where the language says so; m_ltl is
//                           the requirement's lowering; Spot decides to_ltl()
//   classify_move           a claimed Stronger, Weaker or Equal holds on
//   to_ltl() steps_towards/site_steps  every step is stronger than the current
//                           specification
//   determinism             the same draws give the same offspring
//
// A broken contract or an undecided Spot call aborts with a report.
// PEREDUR_FUZZ_SKIP lists the checks to turn off, by the keys at their sites
// (`tlsf-initial`, `zero-tick`, `psp-min-duration`, `slot-merge`), so that a
// run can look past a contract already known broken.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "config.hpp"
#include "fuzz_support.hpp"
#include "genetic/crossover.hpp"
#include "genetic/monotone.hpp"
#include "genetic/mutation.hpp"
#include "genetic/order_moves.hpp"
#include "genetic/order_step.hpp"
#include "genetic/random_source.hpp"
#include "prop_formula.hpp"
#include "psp/mutation.hpp"
#include "psp/order_moves.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "tlsf/crossover.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/mutation.hpp"
#include "tlsf/order_moves.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

using fuzz::ByteConsumer;
using fuzz::generate_formula;

constexpr int k_depth = 2;
constexpr std::uint32_t k_max_ticks = 4;
constexpr std::size_t k_max_slots = 3;
const std::vector<std::string> k_inputs = {"p", "q"};
const std::vector<std::string> k_outputs = {"r", "w"};
const std::vector<std::string> k_all_atoms = {"p", "q", "r", "w"};
const char k_mode[] = "m";

// ------------------------------------------------------------- reporting --

[[noreturn]] void fail(const std::string& what, const std::string& context) {
    std::cerr << "operator contract broken: " << what << "\n" << context;
    std::abort();
}

std::string implication(const std::string& lhs, const std::string& rhs) {
    return "(" + lhs + ") -> (" + rhs + ")";
}

void check_valid(const std::string& claim, const std::string& ltl,
                 const std::string& context) {
    const fuzz::Decision decision = fuzz::decide_valid(ltl);
    if (decision == fuzz::Decision::Valid ||
        decision == fuzz::Decision::OutOfTime) {
        return;
    }
    fail(claim + (decision == fuzz::Decision::Invalid ? " (refuted by Spot)"
                                                      : " (Spot undecided)"),
         context + "  checked: " + ltl + "\n");
}

void check_decided(const std::string& ltl, const std::string& context) {
    if (fuzz::decide_valid(ltl) == fuzz::Decision::Undecided) {
        fail("Spot cannot read to_ltl()", context + "  ltl: " + ltl + "\n");
    }
}

// A claimed order between two lowerings, checked on the lowerings.
void check_order(const char* claim, MoveOrder order, const std::string& parent,
                 const std::string& child, const std::string& context) {
    const std::string name = std::string(claim);
    switch (order) {
        case MoveOrder::Equal:
            check_valid(name + " Equal", implication(parent, child), context);
            check_valid(name + " Equal", implication(child, parent), context);
            break;
        case MoveOrder::Stronger:
            check_valid(name + " Stronger", implication(child, parent),
                        context);
            break;
        case MoveOrder::Weaker:
            check_valid(name + " Weaker", implication(parent, child), context);
            break;
        case MoveOrder::Incomparable:
            break;
    }
}

// Whether the comma-separated list in PEREDUR_FUZZ_SKIP names @p check, so
// that a run can look past a contract already known broken. Unset skips
// nothing.
bool skipped(const std::string& check) {
    static const std::string k_list = [] {
        const char* env = std::getenv("PEREDUR_FUZZ_SKIP");
        return env == nullptr ? std::string() : "," + std::string(env) + ",";
    }();
    return k_list.find("," + check + ",") != std::string::npos;
}

// Thrown where a skipped check would have failed and the input cannot go on.
struct KnownBroken {};

bool is_constant(const std::string& atom) {
    return atom == "true" || atom == "false";
}

// The formula prints, its print reparses to the same print, its atoms come
// from @p allowed, and it is propositional where @p propositional says so.
void check_formula(const Formula& formula,
                   const std::vector<std::string>& allowed, bool propositional,
                   const std::string& where, const std::string& context) {
    const std::string text = formula.to_string();
    const std::optional<Formula> back = Formula::try_parse(text);
    if (!back.has_value() || back->to_string() != text) {
        fail(where + ": formula does not reparse: " + text, context);
    }
    if (propositional && !formula.is_propositional()) {
        fail(where + ": temporal formula where a propositional one belongs: " +
                 text,
             context);
    }
    formula.visit_post_order([&](Formula::Kind kind, const std::string* atom) {
        if (kind != Formula::Kind::Atom || atom == nullptr ||
            is_constant(*atom)) {
            return;
        }
        for (const std::string& name : allowed) {
            if (name == *atom) {
                return;
            }
        }
        fail(where + ": atom '" + *atom + "' is no signal of the side: " + text,
             context);
    });
}

// ------------------------------------------------------------- the draws --

// One probability, coarse so that an arm is often off, often certain.
double probability(ByteConsumer& bytes) {
    static constexpr std::array<double, 5> k_values = {0.0, 0.15, 0.5, 0.85,
                                                       1.0};
    return k_values[bytes.next(k_values.size())];
}

Config operator_config(ByteConsumer& bytes) {
    Config cfg;
    cfg.p_trigger = probability(bytes);
    cfg.p_response = probability(bytes);
    cfg.p_timing = probability(bytes);
    cfg.p_condition_type = probability(bytes);
    cfg.p_scope = probability(bytes);
    cfg.p_stop = probability(bytes);
    cfg.p_monotone = probability(bytes);
    cfg.p_add_assumption = probability(bytes);
    cfg.p_remove_guarantee = probability(bytes);
    cfg.p_conditional_assumption = probability(bytes);
    cfg.tlsf_p_assumption = probability(bytes);
    cfg.tlsf_p_temporal = probability(bytes);
    cfg.tlsf_p_clone_assumption = probability(bytes);
    cfg.tlsf_p_section_move = probability(bytes);
    cfg.psp_p_pattern = probability(bytes);
    cfg.psp_p_scope_kind = probability(bytes);
    cfg.psp_p_count = probability(bytes);
    cfg.psp_p_p = probability(bytes);
    cfg.psp_p_s = probability(bytes);
    cfg.psp_p_q = probability(bytes);
    cfg.psp_p_r = probability(bytes);
    cfg.psp_p_t = probability(bytes);
    cfg.psp_p_z = probability(bytes);
    cfg.direction_gated_mutation = bytes.next(2) == 0;
    cfg.gate_realizable = static_cast<GateRealizable>(bytes.next(3));
    cfg.bisect_steps = bytes.next(2) == 0;
    cfg.blame_targeted_slots = bytes.next(2) == 0;
    cfg.blame_realizable = bytes.next(2) == 0;
    static constexpr std::array<double, 3> k_scales = {0.0, 0.5, 1.0};
    cfg.step_scaling = k_scales[bytes.next(k_scales.size())];
    return cfg;
}

// The state behind a RandomSource reading the input: the bytes left after the
// case's structure, then an engine seeded from the input once they run out,
// so that an operator drawing until it finds something new cannot spin on
// zeros.
struct DrawState {
    ByteConsumer bytes;
    std::mt19937 fallback;
};

RandomSource byte_source(const ByteConsumer& snapshot, std::uint32_t seed) {
    auto state =
        std::make_shared<DrawState>(DrawState{snapshot, std::mt19937(seed)});
    return RandomSource([state](std::size_t bound) -> std::size_t {
        if (state->bytes.exhausted()) {
            return static_cast<std::size_t>(state->fallback()) % bound;
        }
        std::size_t value = state->bytes.next(256);
        if (bound > 256) {
            value = (value << 8) | state->bytes.next(256);
        }
        if (bound > 65536) {
            value = (value << 8) | state->bytes.next(256);
        }
        return value % bound;
    });
}

// Where an operator's draws come from: the input, or, for one input in four,
// a seeded engine, which make_random_source_from_seed builds as a run does.
struct Draws {
    ByteConsumer snapshot;
    std::uint32_t seed = 0;
    bool seeded = false;

    [[nodiscard]] RandomSource make() const {
        return seeded ? make_random_source_from_seed(seed)
                      : byte_source(snapshot, seed);
    }
};

std::uint32_t input_seed(const std::uint8_t* data, std::size_t size) {
    std::uint32_t hash = 2166136261U;
    for (std::size_t i = 0; i < size; ++i) {
        hash = (hash ^ data[i]) * 16777619U;
    }
    return hash;
}

// Picks up to two of @p count indices, for the claims costing a Spot call.
std::vector<std::size_t> pick_some(ByteConsumer& bytes, std::size_t count) {
    std::vector<std::size_t> picked;
    if (count == 0) {
        return picked;
    }
    const std::size_t first = bytes.next(static_cast<std::uint32_t>(count));
    picked.push_back(first);
    if (count > 1 && bytes.next(2) == 0) {
        const std::size_t second =
            (first + 1 + bytes.next(static_cast<std::uint32_t>(count - 1))) %
            count;
        picked.push_back(second);
    }
    return picked;
}

// A propositional formula over @p atoms alone.
std::string formula_over(ByteConsumer& bytes, int depth,
                         const std::vector<std::string>& atoms) {
    if (depth <= 0 || bytes.next(3) == 0) {
        const std::uint32_t choice =
            bytes.next(static_cast<std::uint32_t>(atoms.size()) + 1);
        return choice == atoms.size() ? (bytes.next(2) == 0 ? "true" : "false")
                                      : atoms[choice];
    }
    const std::string lhs = formula_over(bytes, depth - 1, atoms);
    switch (bytes.next(4)) {
        case 0:
            return "!(" + lhs + ")";
        case 1:
            return "(" + lhs + ") & (" + formula_over(bytes, depth - 1, atoms) +
                   ")";
        case 2:
            return "(" + lhs + ") | (" + formula_over(bytes, depth - 1, atoms) +
                   ")";
        default:
            return "(" + lhs + ") -> (" +
                   formula_over(bytes, depth - 1, atoms) + ")";
    }
}

// -------------------------------------------------------------- monotone --

void monotone_case(ByteConsumer& bytes, const Draws& base) {
    const Formula formula(fuzz::generate_ltl(bytes, 3));
    const auto direction = static_cast<MonotoneDirection>(bytes.next(2));
    const std::vector<std::string> atoms(
        k_all_atoms.begin(),
        k_all_atoms.begin() + 1 + bytes.next(k_all_atoms.size()));
    Draws draws = base;
    draws.snapshot = bytes;
    const RandomSource rng = draws.make();
    const Formula result = monotone_rewrite(formula, direction, atoms, rng);
    const std::string context = "  formula: " + formula.to_string() +
                                "\n  result:  " + result.to_string() + "\n";
    check_formula(result, k_all_atoms, false, "monotone_rewrite", context);
    if (result == formula) {
        return;
    }
    const std::string parent = formula.to_string();
    const std::string child = result.to_string();
    if (direction == MonotoneDirection::Weaken) {
        check_valid("monotone_rewrite Weaken", implication(parent, child),
                    context);
    } else {
        check_valid("monotone_rewrite Strengthen", implication(child, parent),
                    context);
    }
}

// ---------------------------------------------------------------- FRETISH --

Timing fret_timing(ByteConsumer& bytes, const std::string& stop) {
    switch (bytes.next(9)) {
        case 0:
            return timing::immediately();
        case 1:
            return timing::next_timepoint();
        case 2:
            return timing::within_ticks(bytes.next(k_max_ticks) + 1);
        case 3:
            return timing::for_ticks(bytes.next(k_max_ticks) + 1);
        case 4:
            return timing::after_ticks(bytes.next(k_max_ticks + 1));
        case 5:
            return timing::eventually();
        case 6:
            return timing::always();
        case 7:
            return timing::until(Formula(stop));
        default:
            return timing::before(Formula(stop));
    }
}

Requirement fret_requirement(ByteConsumer& bytes, bool removed,
                             bool weakenable) {
    const auto kind = static_cast<ScopeKind>(bytes.next(8));
    const std::string stop = generate_formula(bytes, 1);
    const Timing tim = fret_timing(bytes, stop);
    const ConditionType type =
        bytes.next(2) == 0 ? ConditionType::Continual : ConditionType::Trigger;
    const std::string condition = generate_formula(bytes, k_depth);
    const std::string response = generate_formula(bytes, k_depth);
    const Scope scope =
        kind == ScopeKind::Global ? Scope{} : Scope{kind, k_mode};
    return Requirement(Formula(condition), Formula(response), tim, type,
                       weakenable, removed, scope);
}

Specification fret_spec(ByteConsumer& bytes) {
    std::vector<Requirement> assumptions;
    std::vector<Requirement> guarantees;
    const std::size_t n_assumptions = bytes.next(k_max_slots);
    const std::size_t n_guarantees = bytes.next(k_max_slots) + 1;
    for (std::size_t i = 0; i < n_assumptions; ++i) {
        assumptions.push_back(
            fret_requirement(bytes, false, bytes.next(8) != 0));
    }
    for (std::size_t i = 0; i < n_guarantees; ++i) {
        const bool removed = bytes.next(8) == 0;
        guarantees.push_back(
            fret_requirement(bytes, removed, bytes.next(8) != 0));
    }
    return Specification(assumptions, guarantees, k_inputs, k_outputs,
                         {k_mode});
}

std::string fret_slots(const std::vector<Requirement>& reqs) {
    std::string out;
    for (const Requirement& req : reqs) {
        out += std::string("    ") + (req.m_removed ? "[removed] " : "") +
               (req.m_weakenable ? "" : "[locked] ") + req.to_string() + "\n";
    }
    return out;
}

std::string fret_describe(const char* label, const Specification& spec) {
    return std::string("  ") + label + " assumptions:\n" +
           fret_slots(spec.m_assumptions) + "  " + label + " guarantees:\n" +
           fret_slots(spec.m_guarantees);
}

void fret_check_requirement(const Requirement& req, const std::string& where,
                            const std::string& context) {
    if (req.m_ltl != requirement_to_ltl(req)) {
        fail(where + ": m_ltl is not the requirement's lowering", context);
    }
    if (req.m_scope.is_global() != req.m_scope.m_mode.empty()) {
        fail(where + ": scope and mode disagree", context);
    }
    if (!req.m_scope.is_global() && req.m_scope.m_mode != k_mode) {
        fail(where + ": undeclared mode " + req.m_scope.m_mode, context);
    }
    if (req.m_removed) {
        return;
    }
    // `within 0` and `for 0` mean `immediately` to the loader, and
    // timing_implies asserts that it never sees one. `zero-tick` drops the
    // input instead, since every later rule call would abort on it.
    if (const auto* within = std::get_if<timing::WithinTicks>(&req.m_timing);
        (within != nullptr && within->m_ticks == 0) ||
        (std::holds_alternative<timing::ForTicks>(req.m_timing) &&
         std::get<timing::ForTicks>(req.m_timing).m_ticks == 0)) {
        if (skipped("zero-tick")) {
            throw KnownBroken{};
        }
        fail(where + ": zero-tick bound in timing", context);
    }
    check_formula(req.m_condition, k_all_atoms, true, where + " condition",
                  context);
    check_formula(req.m_response, k_all_atoms, true, where + " response",
                  context);
    if (const Formula* stop = timing_stop(req.m_timing)) {
        check_formula(*stop, k_all_atoms, true, where + " stop", context);
    }
}

enum class Operator : std::uint8_t { Mutation, Crossover };

// What an offspring may do to the shape of its parent. @p gate_up is a
// realizable parent under the direction gate, whose steps may restore a
// tombstone and drop an appended assumption; @p n_original_assumptions is how
// many assumptions the original had, below which no slot is appended.
template <typename Spec>
void check_shape(const Spec& parent, const Spec& child, Operator op,
                 bool gate_up, std::size_t n_original_assumptions,
                 const std::string& context) {
    if (child.m_in_atoms != parent.m_in_atoms ||
        child.m_out_atoms != parent.m_out_atoms) {
        fail("offspring changed the signals", context);
    }
    // `slot-merge` drops an input whose offspring lost a slot: the
    // Specification constructor merges a guarantee tombstoned into a copy of
    // an existing tombstone.
    if (child.m_guarantees.size() != parent.m_guarantees.size()) {
        if (skipped("slot-merge")) {
            throw KnownBroken{};
        }
        fail("offspring changed the number of guarantee slots", context);
    }
    const std::size_t n_parent = parent.m_assumptions.size();
    const std::size_t n_child = child.m_assumptions.size();
    const bool assumptions_ok =
        op == Operator::Crossover
            ? n_child == n_parent
            : (gate_up ? n_child + 1 >= n_parent && n_child <= n_parent + 1
                       : n_child >= n_parent && n_child <= n_parent + 1);
    if (!assumptions_ok) {
        fail("offspring has " + std::to_string(n_child) +
                 " assumption slots against the parent's " +
                 std::to_string(n_parent),
             context);
    }
    for (std::size_t i = 0; i < parent.m_guarantees.size(); ++i) {
        const auto& before = parent.m_guarantees[i];
        const auto& after = child.m_guarantees[i];
        if (before.m_removed && !after.m_removed && !gate_up) {
            fail("guarantee " + std::to_string(i) + " came back from removal",
                 context);
        }
        if (!before.m_weakenable && !(after == before)) {
            fail("locked guarantee " + std::to_string(i) + " changed", context);
        }
    }
    const std::size_t n_paired =
        std::min({n_parent, n_child, n_original_assumptions});
    for (std::size_t i = 0; i < n_paired; ++i) {
        const auto& before = parent.m_assumptions[i];
        if (!before.m_weakenable && !(child.m_assumptions[i] == before)) {
            fail("locked assumption " + std::to_string(i) + " changed",
                 context);
        }
        if (child.m_assumptions[i].m_removed) {
            fail("assumption " + std::to_string(i) + " was tombstoned",
                 context);
        }
    }
}

void fret_check_offspring(const Specification& parent,
                          const Specification& child, Operator op, bool gate_up,
                          std::size_t n_original_assumptions,
                          const std::string& context) {
    check_shape(parent, child, op, gate_up, n_original_assumptions, context);
    if (child.m_modes != parent.m_modes) {
        fail("offspring changed the modes", context);
    }
    for (std::size_t i = 0; i < child.m_assumptions.size(); ++i) {
        fret_check_requirement(child.m_assumptions[i],
                               "assumption " + std::to_string(i), context);
    }
    for (std::size_t i = 0; i < child.m_guarantees.size(); ++i) {
        fret_check_requirement(child.m_guarantees[i],
                               "guarantee " + std::to_string(i), context);
    }
}

void fret_requirement_case(ByteConsumer& bytes, const Draws& base) {
    const Config cfg = operator_config(bytes);
    const Requirement req = fret_requirement(bytes, false, true);
    std::vector<Timing> pool = {req.m_timing};
    for (std::size_t i = bytes.next(3); i > 0; --i) {
        pool.push_back(fret_timing(bytes, generate_formula(bytes, 1)));
    }
    const auto direction = static_cast<Direction>(bytes.next(2));
    const std::vector<std::string> modes =
        bytes.next(2) == 0 ? std::vector<std::string>{k_mode}
                           : std::vector<std::string>{};
    StepScale scale;
    switch (bytes.next(3)) {
        case 0:
            scale.m_factor = 0.5;
            break;
        case 1:
            scale.m_factor = 1.5;
            break;
        default:
            break;
    }
    Draws draws = base;
    draws.snapshot = bytes;
    const RandomSource rng = draws.make();
    bool free_rewrite = false;
    const Requirement out =
        mutate_requirement_tracked(req, k_all_atoms, k_inputs, direction, pool,
                                   modes, rng, cfg, &free_rewrite, scale);
    const std::string context =
        "  direction: " +
        std::string(direction == Direction::Weaken ? "weaken" : "strengthen") +
        "\n  parent: " + req.to_string() + "\n  child:  " + out.to_string() +
        "\n";
    fret_check_requirement(out, "mutated requirement", context);
    // With an empty pool the scope keeps its own mode, if any.
    if (!out.m_scope.is_global() && modes.empty() &&
        out.m_scope.m_mode != req.m_scope.m_mode) {
        fail("scope moved onto a mode outside the mode pool", context);
    }
    if (free_rewrite || out.m_ltl == req.m_ltl) {
        return;
    }
    check_valid("directed mutate_requirement",
                direction == Direction::Weaken
                    ? implication(req.m_ltl, out.m_ltl)
                    : implication(out.m_ltl, req.m_ltl),
                context);
}

// What one run of the FRETISH operators produced from one original.
struct FretRun {
    std::vector<Specification> lineage;  // original first, current last
    Specification other;
    Specification child;
    Specification crossed;
    bool stepped = false;
};

bool operator==(const FretRun& lhs, const FretRun& rhs) {
    return lhs.lineage == rhs.lineage && lhs.other == rhs.other &&
           lhs.child == rhs.child && lhs.crossed == rhs.crossed &&
           lhs.stepped == rhs.stepped;
}

FretRun fret_run(const Specification& original, std::size_t rounds,
                 const Config& cfg, const ParentContext* context,
                 const Draws& draws) {
    const RandomSource rng = draws.make();
    FretRun run;
    run.lineage.push_back(original);
    for (std::size_t i = 0; i < rounds; ++i) {
        run.lineage.push_back(
            mutate_specification(run.lineage.back(), rng, cfg));
    }
    run.other = mutate_specification(original, rng, cfg);
    const Specification& current = run.lineage.back();
    run.child = mutate_specification(current, rng, cfg, context, &run.stepped);
    run.crossed = crossover_specifications(current, run.other, rng);
    return run;
}

void fret_case(ByteConsumer& bytes, const Draws& base) {
    const Config cfg = operator_config(bytes);
    const Specification original = fret_spec(bytes);
    const std::size_t rounds = bytes.next(3);
    std::optional<ParentContext> context;
    if (bytes.next(2) == 0) {
        ParentContext ctx;
        static constexpr std::array<double, 3> k_status = {0.0, 0.5, 1.0};
        ctx.status = k_status[bytes.next(k_status.size())];
        ctx.realizable = *ctx.status == 1.0;
        for (std::size_t i = 0; i < original.m_guarantees.size(); ++i) {
            if (bytes.next(2) == 0) {
                ctx.refused_guarantees.push_back(i);
            }
        }
        ctx.original = &original;
        context = ctx;
    }
    const bool check_sites = bytes.next(4) == 0;
    Draws draws = base;
    draws.snapshot = bytes;
    const FretRun run =
        fret_run(original, rounds, cfg, context ? &*context : nullptr, draws);
    if (!(fret_run(original, rounds, cfg, context ? &*context : nullptr,
                   draws) == run)) {
        fail("FRETISH operators are not deterministic",
             fret_describe("original", original));
    }

    const std::size_t n_original = original.m_assumptions.size();
    const std::string base_context = fret_describe("original", original);
    for (std::size_t i = 1; i < run.lineage.size(); ++i) {
        fret_check_offspring(run.lineage[i - 1], run.lineage[i],
                             Operator::Mutation, false, n_original,
                             base_context +
                                 fret_describe("parent", run.lineage[i - 1]) +
                                 fret_describe("child", run.lineage[i]));
    }
    fret_check_offspring(original, run.other, Operator::Mutation, false,
                         n_original,
                         base_context + fret_describe("other", run.other));

    const Specification& current = run.lineage.back();
    const bool gate_up = context.has_value() && cfg.direction_gated_mutation &&
                         context->realizable;
    const std::string child_context = base_context +
                                      fret_describe("parent", current) +
                                      fret_describe("child", run.child);
    fret_check_offspring(current, run.child, Operator::Mutation, gate_up,
                         n_original, child_context);
    const std::string crossed_context = base_context +
                                        fret_describe("first", current) +
                                        fret_describe("second", run.other) +
                                        fret_describe("offspring", run.crossed);
    fret_check_offspring(current, run.crossed, Operator::Crossover, false,
                         n_original, crossed_context);

    // A realizable parent under Towards takes only proved steps and sorted
    // free rewrites, neither of which the rule reads as weaker.
    if (gate_up && cfg.gate_realizable == GateRealizable::Towards &&
        classify_move(current, run.child) == MoveOrder::Weaker) {
        fail("the gate let a realizable parent weaken", child_context);
    }

    check_decided(run.child.to_ltl(), child_context);
    check_order("classify_move (mutation)", classify_move(current, run.child),
                current.to_ltl(), run.child.to_ltl(), child_context);
    check_decided(run.crossed.to_ltl(), crossed_context);
    check_order("classify_move (crossover)",
                classify_move(current, run.crossed), current.to_ltl(),
                run.crossed.to_ltl(), crossed_context);

    std::vector<Step> steps = steps_towards(current, original);
    if (check_sites) {
        const std::vector<Step> sites = site_steps(current, original);
        steps.insert(steps.end(), sites.begin(), sites.end());
    }
    for (const std::size_t k : pick_some(bytes, steps.size())) {
        const Specification& result = steps[k].m_result;
        const std::string step_context =
            base_context + fret_describe("current", current) +
            fret_describe("step result", result) + "  step kind: " +
            std::to_string(static_cast<int>(steps[k].m_kind)) + ", slot " +
            std::to_string(steps[k].m_slot) + "\n";
        if (result == current) {
            fail("a step leaves the specification unchanged", step_context);
        }
        check_valid("steps_towards/site_steps Stronger",
                    implication(result.to_ltl(), current.to_ltl()),
                    step_context);
    }
}

// -------------------------------------------------------------------- PSP --

psp::Pattern psp_pattern(ByteConsumer& bytes) {
    const std::size_t count = bytes.next(k_max_ticks) + 1;
    switch (bytes.next(16)) {
        case 0:
            return psp::pattern::Absence{};
        case 1:
            return psp::pattern::Universality{};
        case 2:
            return psp::pattern::Existence{};
        case 3:
            return psp::pattern::Precedence{};
        case 4:
            return psp::pattern::Response{};
        case 5:
            return psp::pattern::BoundedResponse{count};
        case 6:
            return psp::pattern::BoundedInvariance{count};
        case 7:
            return psp::pattern::BoundedExistence{count};
        case 8:
            return psp::pattern::BoundedRecurrence{count};
        case 9:
            return psp::pattern::MinDuration{count};
        case 10:
            return psp::pattern::MaxDuration{count};
        case 11:
            return psp::pattern::PrecedenceChain21{};
        case 12:
            return psp::pattern::PrecedenceChain12{};
        case 13:
            return psp::pattern::ResponseChain12{};
        case 14:
            return psp::pattern::ResponseChain21{};
        default:
            return psp::pattern::ConstrainedChain{};
    }
}

std::optional<Formula> psp_field(ByteConsumer& bytes, bool read, int depth) {
    if (!read) {
        return std::nullopt;
    }
    return Formula(generate_formula(bytes, depth));
}

psp::Requirement psp_requirement(ByteConsumer& bytes, bool removed,
                                 bool weakenable) {
    if (bytes.next(10) == 0) {
        return psp::Requirement::fixed(Formula(fuzz::generate_ltl(bytes, 2)),
                                       removed);
    }
    const psp::Pattern pattern = psp_pattern(bytes);
    const auto scope = static_cast<psp::PspScopeKind>(bytes.next(5));
    std::optional<Formula> p =
        psp_field(bytes, psp::pattern_uses_p(pattern), k_depth);
    std::optional<Formula> s =
        psp_field(bytes, psp::pattern_uses_s(pattern), k_depth);
    std::optional<Formula> q = psp_field(bytes, psp::scope_uses_q(scope), 1);
    std::optional<Formula> r = psp_field(bytes, psp::scope_uses_r(scope), 1);
    std::optional<Formula> t =
        psp_field(bytes, psp::pattern_uses_t(pattern), 1);
    std::optional<Formula> z =
        psp_field(bytes, psp::pattern_uses_z(pattern), 1);
    return {pattern,      scope,      std::move(p), std::move(s), std::move(q),
            std::move(r), weakenable, removed,      std::move(t), std::move(z)};
}

psp::Specification psp_spec(ByteConsumer& bytes) {
    std::vector<psp::Requirement> assumptions;
    std::vector<psp::Requirement> guarantees;
    const std::size_t n_assumptions = bytes.next(k_max_slots);
    const std::size_t n_guarantees = bytes.next(k_max_slots) + 1;
    for (std::size_t i = 0; i < n_assumptions; ++i) {
        assumptions.push_back(
            psp_requirement(bytes, false, bytes.next(8) != 0));
    }
    for (std::size_t i = 0; i < n_guarantees; ++i) {
        const bool removed = bytes.next(8) == 0;
        guarantees.push_back(
            psp_requirement(bytes, removed, bytes.next(8) != 0));
    }
    return psp::Specification(assumptions, guarantees, k_inputs, k_outputs);
}

std::string psp_slots(const std::vector<psp::Requirement>& reqs) {
    std::string out;
    for (const psp::Requirement& req : reqs) {
        out += std::string("    ") + (req.m_removed ? "[removed] " : "") +
               (req.m_weakenable ? "" : "[locked] ") + req.to_string() + "\n";
    }
    return out;
}

std::string psp_describe(const char* label, const psp::Specification& spec) {
    return std::string("  ") + label + " assumptions:\n" +
           psp_slots(spec.m_assumptions) + "  " + label + " guarantees:\n" +
           psp_slots(spec.m_guarantees);
}

void psp_check_requirement(const psp::Requirement& req,
                           const std::string& where,
                           const std::string& context) {
    if (req.m_ltl != psp::requirement_to_ltl(req)) {
        fail(where + ": m_ltl is not the requirement's lowering", context);
    }
    if (req.is_fixed() && req.m_weakenable) {
        fail(where + ": a fixed requirement is weakenable", context);
    }
    if (req.m_removed) {
        return;
    }
    if (req.is_fixed()) {
        check_formula(*req.m_fixed, k_all_atoms, false, where + " fixed",
                      context);
        return;
    }
    const std::array<std::pair<const char*, const std::optional<Formula>*>, 6>
        fields = {{{"P", &req.m_p},
                   {"S", &req.m_s},
                   {"Q", &req.m_q},
                   {"R", &req.m_r},
                   {"T", &req.m_t},
                   {"Z", &req.m_z}}};
    for (const auto& [name, field] : fields) {
        if (field->has_value()) {
            check_formula(**field, k_all_atoms, true, where + " " + name,
                          context);
        }
    }
}

void psp_check_offspring(const psp::Specification& parent,
                         const psp::Specification& child, Operator op,
                         bool gate_up, std::size_t n_original_assumptions,
                         const std::string& context) {
    check_shape(parent, child, op, gate_up, n_original_assumptions, context);
    for (std::size_t i = 0; i < parent.m_guarantees.size(); ++i) {
        if (parent.m_guarantees[i].is_fixed() &&
            !(child.m_guarantees[i] == parent.m_guarantees[i])) {
            fail("fixed guarantee " + std::to_string(i) + " changed", context);
        }
    }
    for (std::size_t i = 0; i < child.m_assumptions.size(); ++i) {
        psp_check_requirement(child.m_assumptions[i],
                              "assumption " + std::to_string(i), context);
    }
    for (std::size_t i = 0; i < child.m_guarantees.size(); ++i) {
        psp_check_requirement(child.m_guarantees[i],
                              "guarantee " + std::to_string(i), context);
    }
}

void psp_requirement_case(ByteConsumer& bytes, const Draws& base) {
    const Config cfg = operator_config(bytes);
    const psp::Specification spec = psp_spec(bytes);
    const std::size_t slot = bytes.next(spec.m_guarantees.size());
    const psp::Requirement& req = spec.m_guarantees[slot];
    if (req.m_removed) {
        return;
    }
    const auto direction = static_cast<Direction>(bytes.next(2));
    const psp::MutationPoolData pools = psp::mutation_pool_data(spec);
    Draws draws = base;
    draws.snapshot = bytes;
    const RandomSource rng = draws.make();
    bool free_rewrite = false;
    const psp::Requirement out =
        psp::mutate_requirement(req, pools, direction, rng, cfg, &free_rewrite);
    const std::string context =
        "  direction: " +
        std::string(direction == Direction::Weaken ? "weaken" : "strengthen") +
        "\n  parent: " + req.to_string() + "\n  child:  " + out.to_string() +
        "\n" + psp_describe("pool spec", spec);
    psp_check_requirement(out, "mutated requirement", context);
    if (req.is_fixed() && !(out == req)) {
        fail("psp::mutate_requirement changed a fixed requirement", context);
    }
    if (free_rewrite || out.m_ltl == req.m_ltl) {
        return;
    }
    // `psp-min-duration` skips minimum duration, whose count the count arm
    // moves the wrong way.
    if (skipped("psp-min-duration") &&
        (std::holds_alternative<psp::pattern::MinDuration>(req.m_pattern) ||
         std::holds_alternative<psp::pattern::MinDuration>(out.m_pattern))) {
        return;
    }
    check_valid("directed psp::mutate_requirement",
                direction == Direction::Weaken
                    ? implication(req.m_ltl, out.m_ltl)
                    : implication(out.m_ltl, req.m_ltl),
                context);
}

struct PspRun {
    std::vector<psp::Specification> lineage;
    psp::Specification other;
    psp::Specification child;
    psp::Specification crossed;
    bool stepped = false;
};

bool operator==(const PspRun& lhs, const PspRun& rhs) {
    return lhs.lineage == rhs.lineage && lhs.other == rhs.other &&
           lhs.child == rhs.child && lhs.crossed == rhs.crossed &&
           lhs.stepped == rhs.stepped;
}

using PspContext = ParentContextT<psp::Specification>;

PspRun psp_run(const psp::Specification& original, std::size_t rounds,
               const Config& cfg, const PspContext* context,
               const Draws& draws) {
    const RandomSource rng = draws.make();
    PspRun run;
    run.lineage.push_back(original);
    for (std::size_t i = 0; i < rounds; ++i) {
        run.lineage.push_back(
            psp::mutate_specification(run.lineage.back(), rng, cfg));
    }
    run.other = psp::mutate_specification(original, rng, cfg);
    const psp::Specification& current = run.lineage.back();
    run.child =
        psp::mutate_specification(current, rng, cfg, context, &run.stepped);
    run.crossed = psp::crossover_specifications(current, run.other, rng);
    return run;
}

void psp_case(ByteConsumer& bytes, const Draws& base) {
    const Config cfg = operator_config(bytes);
    const psp::Specification original = psp_spec(bytes);
    const std::size_t rounds = bytes.next(3);
    std::optional<PspContext> context;
    if (bytes.next(2) == 0) {
        PspContext ctx;
        static constexpr std::array<double, 3> k_status = {0.0, 0.5, 1.0};
        ctx.status = k_status[bytes.next(k_status.size())];
        ctx.realizable = *ctx.status == 1.0;
        for (std::size_t i = 0; i < original.m_guarantees.size(); ++i) {
            if (bytes.next(2) == 0) {
                ctx.refused_guarantees.push_back(i);
            }
        }
        ctx.original = &original;
        context = ctx;
    }
    const bool check_sites = bytes.next(4) == 0;
    Draws draws = base;
    draws.snapshot = bytes;
    const PspContext* ctx = context ? &*context : nullptr;
    const PspRun run = psp_run(original, rounds, cfg, ctx, draws);
    if (!(psp_run(original, rounds, cfg, ctx, draws) == run)) {
        fail("PSP operators are not deterministic",
             psp_describe("original", original));
    }

    const std::size_t n_original = original.m_assumptions.size();
    const std::string base_context = psp_describe("original", original);
    for (std::size_t i = 1; i < run.lineage.size(); ++i) {
        psp_check_offspring(run.lineage[i - 1], run.lineage[i],
                            Operator::Mutation, false, n_original,
                            base_context +
                                psp_describe("parent", run.lineage[i - 1]) +
                                psp_describe("child", run.lineage[i]));
    }
    psp_check_offspring(original, run.other, Operator::Mutation, false,
                        n_original,
                        base_context + psp_describe("other", run.other));

    const psp::Specification& current = run.lineage.back();
    const bool gate_up = context.has_value() && cfg.direction_gated_mutation &&
                         context->realizable;
    const std::string child_context = base_context +
                                      psp_describe("parent", current) +
                                      psp_describe("child", run.child);
    psp_check_offspring(current, run.child, Operator::Mutation, gate_up,
                        n_original, child_context);
    const std::string crossed_context = base_context +
                                        psp_describe("first", current) +
                                        psp_describe("second", run.other) +
                                        psp_describe("offspring", run.crossed);
    psp_check_offspring(current, run.crossed, Operator::Crossover, false,
                        n_original, crossed_context);

    if (gate_up && cfg.gate_realizable == GateRealizable::Towards &&
        psp::classify_move(current, run.child) == MoveOrder::Weaker) {
        fail("the gate let a realizable parent weaken", child_context);
    }

    check_decided(run.child.to_ltl(), child_context);
    check_order("psp::classify_move (mutation)",
                psp::classify_move(current, run.child), current.to_ltl(),
                run.child.to_ltl(), child_context);
    check_decided(run.crossed.to_ltl(), crossed_context);
    check_order("psp::classify_move (crossover)",
                psp::classify_move(current, run.crossed), current.to_ltl(),
                run.crossed.to_ltl(), crossed_context);

    std::vector<psp::Step> steps = psp::steps_towards(current, original);
    if (check_sites) {
        const std::vector<psp::Step> sites = psp::site_steps(current, original);
        steps.insert(steps.end(), sites.begin(), sites.end());
    }
    for (const std::size_t k : pick_some(bytes, steps.size())) {
        const psp::Specification& result = steps[k].m_result;
        const std::string step_context =
            base_context + psp_describe("current", current) +
            psp_describe("step result", result) + "  step kind: " +
            std::to_string(static_cast<int>(steps[k].m_kind)) + ", slot " +
            std::to_string(steps[k].m_slot) + "\n";
        if (result == current) {
            fail("a step leaves the specification unchanged", step_context);
        }
        check_valid("psp::steps_towards/site_steps Stronger",
                    implication(result.to_ltl(), current.to_ltl()),
                    step_context);
    }
}

// ------------------------------------------------------------------- TLSF --

tlsf::Specification tlsf_spec(ByteConsumer& bytes) {
    tlsf::Specification spec;
    spec.m_semantics = static_cast<tlsf::Semantics>(bytes.next(4));
    spec.m_inputs = k_inputs;
    spec.m_outputs = k_outputs;
    const auto entries = [&](tlsf::Section& section, auto make) {
        for (std::size_t i = bytes.next(3); i > 0; --i) {
            const std::string text = make();
            section.push_back({Formula(text), bytes.next(8) == 0});
        }
    };
    entries(spec.m_initially,
            [&] { return formula_over(bytes, k_depth, k_inputs); });
    entries(spec.m_preset,
            [&] { return formula_over(bytes, k_depth, k_outputs); });
    entries(spec.m_require, [&] { return fuzz::generate_ltl(bytes, 2); });
    entries(spec.m_assume, [&] { return fuzz::generate_ltl(bytes, 2); });
    entries(spec.m_assert, [&] { return fuzz::generate_ltl(bytes, 2); });
    entries(spec.m_guarantee, [&] { return fuzz::generate_ltl(bytes, 2); });
    if (spec.m_guarantee.empty() && spec.m_assert.empty()) {
        spec.m_guarantee.push_back(
            {Formula(fuzz::generate_ltl(bytes, 2)), false});
    }
    return spec;
}

std::string tlsf_describe(const char* label, const tlsf::Specification& spec) {
    return std::string("  ") + label + ":\n" + tlsf::write_slots(spec) + "\n";
}

void tlsf_check_offspring(const tlsf::Specification& parent,
                          const tlsf::Specification& child, Operator op,
                          const std::string& context) {
    if (child.m_inputs != parent.m_inputs ||
        child.m_outputs != parent.m_outputs ||
        child.m_semantics != parent.m_semantics) {
        fail("offspring changed the signals or the semantics", context);
    }
    std::vector<std::string> both = parent.m_inputs;
    both.insert(both.end(), parent.m_outputs.begin(), parent.m_outputs.end());
    const std::array<const tlsf::Section*, 6> before =
        tlsf::sections_of(parent);
    const std::array<const tlsf::Section*, 6> after = tlsf::sections_of(child);
    std::size_t growth = 0;
    for (std::size_t sec = 0; sec < before.size(); ++sec) {
        const auto kind = static_cast<tlsf::SectionKind>(sec);
        const std::string name = tlsf::section_name(kind);
        if (after[sec]->size() < before[sec]->size()) {
            fail(name + " lost a conjunct", context);
        }
        growth += after[sec]->size() - before[sec]->size();
        for (std::size_t j = 0; j < before[sec]->size(); ++j) {
            if ((*before[sec])[j].m_removed && !(*after[sec])[j].m_removed) {
                fail(name + " conjunct " + std::to_string(j) +
                         " came back from removal",
                     context);
            }
        }
        // `tlsf-initial` skips the propositional check on INITIALLY and
        // PRESET, which tlsf_crossover breaks by joining under U or W.
        const bool initial =
            !skipped("tlsf-initial") && (kind == tlsf::SectionKind::Initially ||
                                         kind == tlsf::SectionKind::Preset);
        const std::vector<std::string>& allowed =
            kind == tlsf::SectionKind::Initially
                ? parent.m_inputs
                : (kind == tlsf::SectionKind::Preset ? parent.m_outputs : both);
        for (std::size_t j = 0; j < after[sec]->size(); ++j) {
            const tlsf::SectionEntry& entry = (*after[sec])[j];
            if (!entry.m_removed) {
                check_formula(entry.m_formula, allowed, initial,
                              name + " " + std::to_string(j), context);
            }
        }
    }
    if (growth > (op == Operator::Crossover ? 0U : 1U)) {
        fail("offspring grew by " + std::to_string(growth) + " conjuncts",
             context);
    }
}

struct TlsfRun {
    std::vector<tlsf::Specification> lineage;
    tlsf::Specification other;
    tlsf::Specification child;
    tlsf::Specification crossed;
};

bool operator==(const TlsfRun& lhs, const TlsfRun& rhs) {
    return lhs.lineage == rhs.lineage && lhs.other == rhs.other &&
           lhs.child == rhs.child && lhs.crossed == rhs.crossed;
}

TlsfRun tlsf_run(const tlsf::Specification& original, std::size_t rounds,
                 const Config& cfg, const Draws& draws) {
    const RandomSource rng = draws.make();
    TlsfRun run;
    run.lineage.push_back(original);
    for (std::size_t i = 0; i < rounds; ++i) {
        run.lineage.push_back(tlsf_mutate(run.lineage.back(), rng, cfg));
    }
    run.other = tlsf_mutate(original, rng, cfg);
    run.child = tlsf_mutate(run.lineage.back(), rng, cfg);
    run.crossed = tlsf_crossover(run.lineage.back(), run.other, rng);
    return run;
}

void tlsf_case(ByteConsumer& bytes, const Draws& base) {
    const Config cfg = operator_config(bytes);
    const tlsf::Specification original = tlsf_spec(bytes);
    const std::size_t rounds = bytes.next(3);
    Draws draws = base;
    draws.snapshot = bytes;
    const TlsfRun run = tlsf_run(original, rounds, cfg, draws);
    if (!(tlsf_run(original, rounds, cfg, draws) == run)) {
        fail("TLSF operators are not deterministic",
             tlsf_describe("original", original));
    }

    const std::string base_context = tlsf_describe("original", original);
    for (std::size_t i = 1; i < run.lineage.size(); ++i) {
        tlsf_check_offspring(
            run.lineage[i - 1], run.lineage[i], Operator::Mutation,
            base_context + tlsf_describe("parent", run.lineage[i - 1]) +
                tlsf_describe("child", run.lineage[i]));
    }
    tlsf_check_offspring(original, run.other, Operator::Mutation,
                         base_context + tlsf_describe("other", run.other));
    const tlsf::Specification& current = run.lineage.back();
    const std::string child_context = base_context +
                                      tlsf_describe("parent", current) +
                                      tlsf_describe("child", run.child);
    tlsf_check_offspring(current, run.child, Operator::Mutation, child_context);
    const std::string crossed_context = base_context +
                                        tlsf_describe("first", current) +
                                        tlsf_describe("second", run.other) +
                                        tlsf_describe("offspring", run.crossed);
    tlsf_check_offspring(current, run.crossed, Operator::Crossover,
                         crossed_context);

    check_decided(run.child.to_ltl(), child_context);
    check_order("tlsf::classify_move (mutation)",
                tlsf::classify_move(current, run.child), current.to_ltl(),
                run.child.to_ltl(), child_context);
    check_decided(run.crossed.to_ltl(), crossed_context);
    check_order("tlsf::classify_move (crossover)",
                tlsf::classify_move(current, run.crossed), current.to_ltl(),
                run.crossed.to_ltl(), crossed_context);

    const std::vector<tlsf::Step> steps =
        tlsf::steps_towards(current, original);
    for (const std::size_t k : pick_some(bytes, steps.size())) {
        const tlsf::Specification& result = steps[k].m_result;
        const std::string step_context =
            base_context + tlsf_describe("current", current) +
            tlsf_describe("step result", result) + "  step kind: " +
            std::to_string(static_cast<int>(steps[k].m_kind)) + ", slot " +
            std::to_string(steps[k].m_slot) + "\n";
        if (result == current) {
            fail("a step leaves the specification unchanged", step_context);
        }
        check_valid("tlsf::steps_towards Stronger",
                    implication(result.to_ltl(), current.to_ltl()),
                    step_context);
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 4) {
        return 0;
    }
    ByteConsumer bytes(data, size);
    Draws draws{bytes, input_seed(data, size), false};
    draws.seeded = bytes.next(4) == 0;
    try {
        switch (bytes.next(6)) {
            case 0:
                monotone_case(bytes, draws);
                break;
            case 1:
                fret_requirement_case(bytes, draws);
                break;
            case 2:
                psp_requirement_case(bytes, draws);
                break;
            case 3:
                fret_case(bytes, draws);
                break;
            case 4:
                psp_case(bytes, draws);
                break;
            default:
                tlsf_case(bytes, draws);
                break;
        }
    } catch (const KnownBroken&) {
        // A skipped check fired; the input says nothing more.
    }
    return 0;
}
