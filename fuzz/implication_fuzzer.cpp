// libFuzzer soundness target for the implication rules, which settle queries
// without a solver and so drop a repair silently when wrong.
//
// Each input decodes into a stronger candidate and a weaker one derived from it
// field by field, so that the rules have something to prove. Whatever a rule
// claims is then put to ltlfilt:
//
//   requirement_implies(a, b)       a.m_ltl -> b.m_ltl is valid
//   spec_implies_by_rule(f, d)      f.to_ltl() -> d.to_ltl() is valid
//   residual_destination(f, d) = r  (f -> d) <-> (f -> r) is valid
//
// for the FRETISH rules (filter/implication_check.hpp, over timing_implies and
// scope_implies), the PSP ones (psp/implication.hpp, over the tables
// transcribed from docs/dev/psp-orders.json) and the TLSF ones
// (tlsf/implication.hpp, over Spot's syntactic implication). For TLSF the
// claims are checked section by section, as the pair order reads them, and on
// the whole lowering, which the pair order implies. A claim ltlfilt
// refutes or cannot decide aborts, and libFuzzer keeps the input. A rule that
// proves nothing is never wrong, so incompleteness is not reported.
//
// One Spot call per claim, through the fork server. Most inputs claim nothing.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "filter/implication_check.hpp"
#include "fuzz_check.hpp"
#include "fuzz_support.hpp"
#include "psp/implication.hpp"
#include "psp/requirement.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "tlsf/implication.hpp"
#include "tlsf/specification.hpp"
#include "tlsf/writer.hpp"

namespace {

using fuzz::ByteConsumer;
using fuzz::generate_formula;

constexpr int k_depth = 6;
constexpr std::uint32_t k_max_ticks = 6;
constexpr std::size_t k_max_slots = 5;

void check_valid(const char* claim, const std::string& ltl,
                 const std::string& context) {
    const fuzz::Decision decision = fuzz::decide_valid(ltl);
    if (decision == fuzz::Decision::Valid ||
        decision == fuzz::Decision::NoVerdict) {
        return;
    }
    const bool refuted = decision == fuzz::Decision::Invalid;
    fuzz::fail(fuzz::key_from(refuted ? std::string(claim)
                                      : std::string(claim) + " undecided"),
               std::string(refuted ? "unsound implication rule: "
                                   : "ltlfilt could not decide: ") +
                   claim + "\n" + context + "  checked: " + ltl + "\n");
}

// A formula related to `base`: itself, a fresh one, or `base` strengthened or
// weakened by a conjunct or disjunct, so that propositional steps hold often.
std::string derive_formula(ByteConsumer& bytes, const std::string& base) {
    switch (bytes.next(5)) {
        case 0:
        case 1:
            return base;
        case 2:
            return generate_formula(bytes, k_depth);
        case 3:
            return "(" + base + ") & (" + generate_formula(bytes, 1) + ")";
        default:
            return "(" + base + ") | (" + generate_formula(bytes, 1) + ")";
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

ScopeKind fret_scope_kind(ByteConsumer& bytes) {
    return static_cast<ScopeKind>(bytes.next(8));
}

std::string fret_mode(ByteConsumer& bytes) {
    if (bytes.next(3) != 0) {
        return "m";
    }
    const std::string mode = canonical_mode(generate_formula(bytes, 1));
    return is_bare_mode(mode) ? "m" : mode;
}

Scope fret_scope(ScopeKind kind, const std::string& mode) {
    return kind == ScopeKind::Global ? Scope{} : Scope{kind, mode};
}

Requirement fret_requirement(ByteConsumer& bytes, bool removed) {
    const ScopeKind kind = fret_scope_kind(bytes);
    const std::string mode = fret_mode(bytes);
    const std::string stop = generate_formula(bytes, 1);
    const Timing tim = fret_timing(bytes, stop);
    const ConditionType type =
        bytes.next(2) == 0 ? ConditionType::Continual : ConditionType::Trigger;
    const std::string condition = generate_formula(bytes, k_depth);
    const std::string response = generate_formula(bytes, k_depth);
    return Requirement(Formula(condition), Formula(response), tim, type,
                       /*weakenable=*/true, removed, fret_scope(kind, mode));
}

// A requirement each of whose fields is kept, moved a little, or redrawn.
Requirement fret_derive(ByteConsumer& bytes, const Requirement& base,
                        bool removed) {
    const std::string condition =
        derive_formula(bytes, base.m_condition.to_string());
    const std::string response =
        derive_formula(bytes, base.m_response.to_string());
    const Formula* base_stop = timing_stop(base.m_timing);
    const std::string stop = derive_formula(
        bytes, base_stop != nullptr ? base_stop->to_string()
                                    : generate_formula(bytes, 1));
    Timing tim = base.m_timing;
    if (bytes.next(2) == 0) {
        tim = fret_timing(bytes, stop);
    } else if (base_stop != nullptr) {
        tim = std::holds_alternative<timing::Until>(base.m_timing)
                  ? timing::until(Formula(stop))
                  : timing::before(Formula(stop));
    }
    ConditionType type = base.m_condition_type;
    if (bytes.next(4) == 0) {
        type = type == ConditionType::Trigger ? ConditionType::Continual
                                              : ConditionType::Trigger;
    }
    Scope scope = base.m_scope;
    if (bytes.next(2) == 0) {
        const std::string mode =
            scope.is_global() ? fret_mode(bytes) : scope.m_mode;
        scope = fret_scope(fret_scope_kind(bytes), mode);
    }
    return Requirement(Formula(condition), Formula(response), tim, type,
                       /*weakenable=*/true, removed, scope);
}

std::string fret_describe(const Specification& from,
                          const Specification& dest) {
    return "  from:\n" + from.to_string() + "\n  dest:\n" + dest.to_string() +
           "\n";
}

void fret_case(ByteConsumer& bytes) {
    std::vector<Requirement> from_a;
    std::vector<Requirement> from_g;
    std::vector<Requirement> dest_a;
    std::vector<Requirement> dest_g;
    const std::size_t n_assumptions = bytes.next(k_max_slots + 1);
    const std::size_t n_guarantees = bytes.next(k_max_slots) + 1;
    // Assumptions run the other way: dest's must imply from's.
    for (std::size_t i = 0; i < n_assumptions; ++i) {
        dest_a.push_back(fret_requirement(bytes, bytes.next(8) == 0));
        from_a.push_back(fret_derive(bytes, dest_a.back(), bytes.next(8) == 0));
    }
    for (std::size_t i = 0; i < n_guarantees; ++i) {
        from_g.push_back(fret_requirement(bytes, bytes.next(8) == 0));
        dest_g.push_back(fret_derive(bytes, from_g.back(), bytes.next(8) == 0));
    }

    for (std::size_t i = 0; i < n_guarantees; ++i) {
        if (!from_g[i].m_removed && !dest_g[i].m_removed &&
            requirement_implies(from_g[i], dest_g[i])) {
            check_valid(
                "requirement_implies",
                "(" + from_g[i].m_ltl + ") -> (" + dest_g[i].m_ltl + ")",
                "  stronger: " + from_g[i].to_string() +
                    "\n  weaker:   " + dest_g[i].to_string() + "\n");
        }
    }

    const Specification from(from_a, from_g);
    const Specification dest(dest_a, dest_g);
    const std::string f_ltl = from.to_ltl();
    const std::string d_ltl = dest.to_ltl();
    if (spec_implies_by_rule(from, dest, live_lowerings(from.m_guarantees),
                             live_lowerings(dest.m_assumptions),
                             requirement_implies)) {
        check_valid("spec_implies_by_rule",
                    "(" + f_ltl + ") -> (" + d_ltl + ")",
                    fret_describe(from, dest));
    }
    if (const std::optional<Specification> residual =
            residual_destination(from, dest)) {
        check_valid("residual_destination",
                    "((" + f_ltl + ") -> (" + d_ltl + ")) <-> ((" + f_ltl +
                        ") -> (" + residual->to_ltl() + "))",
                    fret_describe(from, dest) + "  residual:\n" +
                        residual->to_string() + "\n");
    }
}

// -------------------------------------------------------------------- PSP --

psp::Pattern psp_pattern(ByteConsumer& bytes) {
    const std::size_t count = bytes.next(k_max_ticks) + 1;
    switch (bytes.next(9)) {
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
        default:
            return psp::pattern::BoundedRecurrence{count};
    }
}

psp::PspScopeKind psp_scope(ByteConsumer& bytes) {
    return static_cast<psp::PspScopeKind>(bytes.next(5));
}

std::optional<Formula> psp_field(bool read, const std::string& text) {
    return read ? std::optional<Formula>(Formula(text)) : std::nullopt;
}

// The field's text, or a fresh formula where the base does not read it.
std::string psp_text(ByteConsumer& bytes, const std::optional<Formula>& field) {
    return field ? field->to_string() : generate_formula(bytes, k_depth);
}

psp::Requirement psp_build(const psp::Pattern& pattern, psp::PspScopeKind scope,
                           const std::string& p_text, const std::string& s_text,
                           const std::string& q_text, const std::string& r_text,
                           bool removed) {
    return {pattern,
            scope,
            psp_field(psp::pattern_uses_p(pattern), p_text),
            psp_field(psp::pattern_uses_s(pattern), s_text),
            psp_field(psp::scope_uses_q(scope), q_text),
            psp_field(psp::scope_uses_r(scope), r_text),
            /*weakenable=*/true,
            removed};
}

psp::Requirement psp_requirement(ByteConsumer& bytes, bool removed) {
    const psp::Pattern pattern = psp_pattern(bytes);
    const psp::PspScopeKind scope = psp_scope(bytes);
    const std::string p_text = generate_formula(bytes, k_depth);
    const std::string s_text = generate_formula(bytes, k_depth);
    const std::string q_text = generate_formula(bytes, 1);
    const std::string r_text = generate_formula(bytes, 1);
    return psp_build(pattern, scope, p_text, s_text, q_text, r_text, removed);
}

psp::Requirement psp_derive(ByteConsumer& bytes, const psp::Requirement& base,
                            bool removed) {
    const psp::Pattern pattern =
        bytes.next(2) == 0 ? psp_pattern(bytes) : base.m_pattern;
    const psp::PspScopeKind scope =
        bytes.next(2) == 0 ? psp_scope(bytes) : base.m_scope;
    const std::string p_text = derive_formula(bytes, psp_text(bytes, base.m_p));
    const std::string s_text = derive_formula(bytes, psp_text(bytes, base.m_s));
    const std::string q_text = derive_formula(bytes, psp_text(bytes, base.m_q));
    const std::string r_text = derive_formula(bytes, psp_text(bytes, base.m_r));
    return psp_build(pattern, scope, p_text, s_text, q_text, r_text, removed);
}

std::string psp_list(const std::vector<psp::Requirement>& reqs) {
    std::string out;
    for (const psp::Requirement& req : reqs) {
        out += std::string("    ") + (req.m_removed ? "[removed] " : "") +
               req.to_string() + "\n";
    }
    return out;
}

std::string psp_describe(const psp::Specification& from,
                         const psp::Specification& dest) {
    return "  from assumptions:\n" + psp_list(from.m_assumptions) +
           "  from guarantees:\n" + psp_list(from.m_guarantees) +
           "  dest assumptions:\n" + psp_list(dest.m_assumptions) +
           "  dest guarantees:\n" + psp_list(dest.m_guarantees);
}

void psp_case(ByteConsumer& bytes) {
    std::vector<psp::Requirement> from_a;
    std::vector<psp::Requirement> from_g;
    std::vector<psp::Requirement> dest_a;
    std::vector<psp::Requirement> dest_g;
    const std::size_t n_assumptions = bytes.next(k_max_slots + 1);
    const std::size_t n_guarantees = bytes.next(k_max_slots) + 1;
    for (std::size_t i = 0; i < n_assumptions; ++i) {
        dest_a.push_back(psp_requirement(bytes, bytes.next(8) == 0));
        from_a.push_back(psp_derive(bytes, dest_a.back(), bytes.next(8) == 0));
    }
    for (std::size_t i = 0; i < n_guarantees; ++i) {
        from_g.push_back(psp_requirement(bytes, bytes.next(8) == 0));
        dest_g.push_back(psp_derive(bytes, from_g.back(), bytes.next(8) == 0));
    }

    for (std::size_t i = 0; i < n_guarantees; ++i) {
        if (!from_g[i].m_removed && !dest_g[i].m_removed &&
            psp::requirement_implies(from_g[i], dest_g[i])) {
            check_valid(
                "psp::requirement_implies",
                "(" + from_g[i].m_ltl + ") -> (" + dest_g[i].m_ltl + ")",
                "  stronger: " + from_g[i].to_string() +
                    "\n  weaker:   " + dest_g[i].to_string() + "\n");
        }
    }

    const psp::Specification from(from_a, from_g);
    const psp::Specification dest(dest_a, dest_g);
    const std::string f_ltl = from.to_ltl();
    const std::string d_ltl = dest.to_ltl();
    if (psp::spec_implies_by_rule(from, dest)) {
        check_valid("psp::spec_implies_by_rule",
                    "(" + f_ltl + ") -> (" + d_ltl + ")",
                    psp_describe(from, dest));
    }
    if (const std::optional<psp::Specification> residual =
            psp::residual_destination(from, dest)) {
        check_valid("psp::residual_destination",
                    "((" + f_ltl + ") -> (" + d_ltl + ")) <-> ((" + f_ltl +
                        ") -> (" + residual->to_ltl() + "))",
                    psp_describe(from, dest) + "  residual guarantees:\n" +
                        psp_list(residual->m_guarantees));
    }
}

// ------------------------------------------------------------------- TLSF --

constexpr int k_tlsf_depth = 8;
constexpr std::size_t k_tlsf_max_entries = 4;

// An LTL formula related to `base`, by the moves the TLSF rules can prove.
std::string derive_ltl(ByteConsumer& bytes, const std::string& base) {
    switch (bytes.next(9)) {
        case 0:
        case 1:
            return base;
        case 2:
            return fuzz::generate_ltl(bytes, k_tlsf_depth);
        case 3:
            return "(" + base + ") & (" + fuzz::generate_ltl(bytes, 1) + ")";
        case 4:
            return "(" + base + ") | (" + fuzz::generate_ltl(bytes, 1) + ")";
        case 5:
            return "G(" + base + ")";
        case 6:
            return "F(" + base + ")";
        case 7:
            return "X(" + base + ")";
        default:
            return "(" + base + ") W (" + fuzz::generate_ltl(bytes, 1) + ")";
    }
}

tlsf::SectionEntry tlsf_entry(const std::string& text, bool removed) {
    return {Formula(text), removed};
}

// Fills each of the six sections of `from` and `dest` with up to two entries,
// dest's derived from from's; derive_ltl moves along the order in both
// directions, so environment sections get comparable pairs as often as system
// ones.
void tlsf_pair(ByteConsumer& bytes, tlsf::Specification& from,
               tlsf::Specification& dest) {
    const std::array<tlsf::Section*, 6> from_sections =
        tlsf::mutable_sections_of(from);
    const std::array<tlsf::Section*, 6> dest_sections =
        tlsf::mutable_sections_of(dest);
    for (std::size_t sec = 0; sec < from_sections.size(); ++sec) {
        const std::size_t n_entries = bytes.next(k_tlsf_max_entries + 1);
        for (std::size_t i = 0; i < n_entries; ++i) {
            const std::string base = fuzz::generate_ltl(bytes, k_tlsf_depth);
            from_sections[sec]->push_back(tlsf_entry(base, bytes.next(8) == 0));
            if (bytes.next(6) != 0) {
                dest_sections[sec]->push_back(
                    tlsf_entry(derive_ltl(bytes, base), bytes.next(8) == 0));
            }
        }
    }
}

std::string tlsf_section_ltl(const tlsf::Section& section) {
    std::string out = "true";
    for (const Formula& formula : tlsf::live_formulae(section)) {
        out += " & (" + formula.to_string() + ")";
    }
    return out;
}

// The pair order, section by section: a system section of `stronger` implies
// the same section of `weaker`, and an environment section of `weaker` the
// same section of `stronger`.
void check_pair_order(const char* claim, const tlsf::Specification& stronger,
                      const tlsf::Specification& weaker,
                      const std::string& context) {
    const std::array<const tlsf::Section*, 6> strong =
        tlsf::sections_of(stronger);
    const std::array<const tlsf::Section*, 6> weak = tlsf::sections_of(weaker);
    for (std::size_t sec = 0; sec < strong.size(); ++sec) {
        const auto kind = static_cast<tlsf::SectionKind>(sec);
        const std::string above = tlsf_section_ltl(*strong[sec]);
        const std::string below = tlsf_section_ltl(*weak[sec]);
        const bool system = tlsf::is_guarantee_section(kind);
        check_valid(claim,
                    system ? "(" + above + ") -> (" + below + ")"
                           : "(" + below + ") -> (" + above + ")",
                    context + "  section: " + tlsf::section_name(kind) + "\n");
    }
    check_valid(claim,
                "(" + stronger.to_ltl() + ") -> (" + weaker.to_ltl() + ")",
                context + "  on the whole lowering\n");
}

std::string tlsf_describe(const tlsf::Specification& from,
                          const tlsf::Specification& dest) {
    return "  from:\n" + tlsf::write_slots(from) + "\n  dest:\n" +
           tlsf::write_slots(dest) + "\n";
}

void tlsf_case(ByteConsumer& bytes) {
    tlsf::Specification from;
    from.m_semantics = static_cast<tlsf::Semantics>(bytes.next(4));
    // The first half of the case's atoms are inputs, the rest outputs.
    for (std::size_t i = 0; i < bytes.atoms(); ++i) {
        (i < bytes.atoms() / 2 ? from.m_inputs : from.m_outputs)
            .emplace_back(fuzz::k_atoms[i]);
    }
    tlsf::Specification dest = from;
    tlsf_pair(bytes, from, dest);
    const std::string context = tlsf_describe(from, dest);

    // Slot claims, within each section and in both directions.
    const auto check_slots = [&](const std::vector<tlsf::OrderedSlot>& lhs,
                                 const std::vector<tlsf::OrderedSlot>& rhs) {
        for (const tlsf::OrderedSlot& above : lhs) {
            for (const tlsf::OrderedSlot& below : rhs) {
                if (above.m_removed || below.m_removed ||
                    above.m_section != below.m_section) {
                    continue;
                }
                const std::string a = above.m_formula.to_string();
                const std::string b = below.m_formula.to_string();
                const std::string pair =
                    "  above: " + a + "\n  below: " + b +
                    "\n  section: " + tlsf::section_name(above.m_section) +
                    "\n";
                if (tlsf::formula_implies_syntactically(above.m_formula,
                                                        below.m_formula)) {
                    check_valid("tlsf::formula_implies_syntactically",
                                "(" + a + ") -> (" + b + ")", pair);
                }
                if (tlsf::requirement_implies(above, below)) {
                    check_valid("tlsf::requirement_implies",
                                tlsf::is_guarantee_section(above.m_section)
                                    ? "(" + a + ") -> (" + b + ")"
                                    : "(" + b + ") -> (" + a + ")",
                                pair);
                }
            }
        }
    };
    check_slots(tlsf::guarantee_slots(from), tlsf::guarantee_slots(dest));
    check_slots(tlsf::assumption_slots(from), tlsf::assumption_slots(dest));
    check_slots(tlsf::assumption_slots(dest), tlsf::assumption_slots(from));

    if (tlsf::spec_implies_by_rule(from, dest)) {
        check_pair_order("tlsf::spec_implies_by_rule", from, dest, context);
    }
    switch (tlsf::classify_move(from, dest)) {
        case MoveOrder::Equal:
            check_pair_order("tlsf::classify_move Equal", from, dest, context);
            check_pair_order("tlsf::classify_move Equal", dest, from, context);
            break;
        case MoveOrder::Stronger:
            check_pair_order("tlsf::classify_move Stronger", dest, from,
                             context);
            break;
        case MoveOrder::Weaker:
            check_pair_order("tlsf::classify_move Weaker", from, dest, context);
            break;
        case MoveOrder::Incomparable:
            break;
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                      std::size_t size) {
    if (size < 4) {
        return 0;
    }
    ByteConsumer bytes(data, size);
    // Sizes from an A/B on av2 with full-length inputs: five slots, four TLSF
    // entries and odds of 1 in 5 gave the most features; eight slots and
    // odds of 1 in 8 cut exec/s by 60%.
    bytes.draw_atom_count(2, 10);
    bytes.set_stop_odds(5, 5);
    return fuzz::run([&] {
        switch (bytes.next(3)) {
            case 0:
                fret_case(bytes);
                break;
            case 1:
                psp_case(bytes);
                break;
            default:
                tlsf_case(bytes);
                break;
        }
    });
}
