#pragma once

/// @file filter.hpp
/// @brief The TLSF vacuity tests and implication check. Deduplication, the
///        bloat cap, well-separation, the implication filter and the
///        correctness table are shared with the FRETISH path and instantiated
///        for tlsf::Specification in the `filter/` headers.

#include <cstddef>
#include <optional>

#include "config/enums.hpp"
#include "genetic/generation.hpp"
#include "runner/black.hpp"
#include "tlsf/specification.hpp"

/// Whether @p spec carries a section formula that is a trivial literal: `false`
/// in an assumption section (INITIALLY, REQUIRE, ASSUME), or `true` in a
/// guarantee section (PRESET, ASSERT, GUARANTEE). Either makes
/// `(assumptions) -> (guarantees)` hold for free — the first falsifies the
/// antecedent, the second contributes a no-op conjunct to the consequent.
/// A tlsf::Specification has no condition/response split, so this is where the
/// FRETISH false-condition and true-guarantee tests land on this path.
///
/// Purely syntactic, so it costs no solver call and is checked first. `true`
/// and `false` are ordinary atoms in this AST. Both cases are subsumed by the
/// semantic tests below — a `false` conjunct makes the assumption side
/// unsatisfiable, a `true` one makes a guarantee valid — and are kept as their
/// fast path. Unlike on the FRETISH path, where a `false` *condition* lowers to
/// a satisfiable assumption and nothing semantic rejects it. A `true` part of
/// a group (tlsf::SectionEntry::m_group) counts only when every live part of
/// its group is `true`.
bool tlsf_is_trivially_vacuous(const tlsf::Specification& spec);

/// Whether @p spec's assumption-side conjunction (INITIALLY, REQUIRE, ASSUME)
/// is unsatisfiable, making the spec vacuously realizable: a false antecedent
/// turns `(assumptions) -> (guarantees)` into a tautology whatever the
/// guarantees say, so such a spec is not a repair. The TLSF counterpart of
/// specification_has_unsatisfiable_assumptions, and the same check — the two
/// differ only in how they reach the assumption conjunction.
///
/// Conservative under uncertainty: a spec with no assumption formulae, or one
/// whose satisfiability check times out, is reported as not vacuous, so a slow
/// check never silently discards a candidate.
bool tlsf_has_unsatisfiable_assumptions(const tlsf::Specification& spec,
                                        SatisfiabilityChecker& checker);

/// Whether any single guarantee-section formula of @p spec (PRESET, ASSERT,
/// GUARANTEE) is *valid* — its negation unsatisfiable — and so demands nothing
/// of the system. The TLSF counterpart of specification_has_valid_guarantee,
/// including its reasons for splitting the guarantee side per formula while
/// the assumption side stays one joint satisfiability query. ASSERT is
/// G-wrapped by the lowering, but `G psi` is valid exactly when psi is, so the
/// raw section formula is the query. Returns on the first valid formula found;
/// a formula whose check times out is read as falsifiable. The parts of a
/// group (tlsf::SectionEntry::m_group) count as one formula, valid when each
/// part is.
bool tlsf_has_valid_guarantee(const tlsf::Specification& spec,
                              SatisfiabilityChecker& checker);

/// Whether @p spec is vacuous by any of the tests above, cheapest first: the
/// syntactic screen costs nothing, the guarantee check is a small query against
/// a cache keyed per section formula, and the assumption conjunction is one
/// large query whose key changes whenever any assumption mutates. The TLSF
/// counterpart of specification_is_vacuous.
///
/// Shared by the per-generation filter below and the final repair screen in
/// tlsf::run_repair — the filter can be disabled outright, and elites bypass
/// the offspring filters anyway, so the screen cannot rely on it having seen
/// the specifications it is about to write out.
bool tlsf_is_vacuous(const tlsf::Specification& spec,
                     SatisfiabilityChecker& checker);

/// Whether spec @p from logically implies spec @p dest: true when
/// `(from.to_ltl()) & !(dest.to_ltl())` is unsatisfiable, false when
/// satisfiable, nullopt when the black query times out. A complete
/// whole-formula check, as `spec_implies` is on the FRETISH path.
///
/// Where the two share their environment sections, conjuncts of `dest` that
/// `from` covers in the same system section are dropped from `dest` first
/// (tlsf_residual_destination), and a `dest` left with none is implied with no
/// query.
std::optional<bool> tlsf_spec_implies(const tlsf::Specification& from,
                                      const tlsf::Specification& dest,
                                      SatisfiabilityChecker& checker);

/// Whether spec @p from implies spec @p dest under @p order. Implication is
/// the whole-lowering query above. Pair is section by section: each of
/// INITIALLY, REQUIRE and ASSUME of @p dest implies the same section of
/// @p from, and each of PRESET, ASSERT and GUARANTEE of @p from implies the
/// same section of @p dest, every section as the raw conjunction of its live
/// conjuncts, and the two have the same semantics.
///
/// Whole-side conjunctions would not do. The strict lowering reads REQUIRE
/// twice, as `G psi_e` in the antecedent and in the guard `psi_s W !psi_e`, so
/// moving a REQUIRE conjunct `p` into ASSUME as `G p` keeps the assumption
/// conjunction and turns `psi_s W !p` into `G psi_s`, a strictly stronger
/// specification. Section by section is a sub-order of the implication
/// order, since the lowering is monotone in each section: antitone in the
/// three environment sections and monotone in the three system ones. REQUIRE
/// and ASSERT are compared pointwise rather than under `G`, as the `W` guard
/// reads them at each position. A conjunct of the weaker side of a section's
/// query drops out of it where the stronger side carries it too, or where
/// tlsf::formula_implies_syntactically proves that one live conjunct of the
/// stronger side implies it, the stronger side then implying it on its own.
std::optional<bool> tlsf_spec_implies(const tlsf::Specification& from,
                                      const tlsf::Specification& dest,
                                      SatisfiabilityChecker& checker,
                                      ImplicationOrder order);

/// Whether some live system conjunct of @p spec holds on every trace its
/// context in the lowering admits, so that it demands nothing the
/// environment sections do not already fix. The context is the one
/// `to_ltl_formula` gives the conjunct: a PRESET conjunct sits under INITIALLY;
/// a GUARANTEE conjunct, and a non-strict ASSERT conjunct as `G a`, under
/// INITIALLY, `G` REQUIRE and ASSUME; a strict ASSERT conjunct `a` as
/// `a W !psi_e` under INITIALLY. A conjunct with an empty context is skipped,
/// as tlsf_has_valid_guarantee already decides it, and an undecided query reads
/// as not valid. The parts of a group (tlsf::SectionEntry::m_group) are judged
/// together: the group demands nothing only when each live part holds in its
/// own context, a part with an empty context by plain validity. The Spectra
/// reader groups the parts of a safety constraint it splits to shift `PREV`
/// away, whose step-0 part an initial assumption can make redundant while the
/// constraint is not.
bool tlsf_has_guarantee_valid_under_assumptions(const tlsf::Specification& spec,
                                                SatisfiabilityChecker& checker);

/// `dest` with every live PRESET, ASSERT and GUARANTEE conjunct that `from`
/// covers in the same section marked removed, or nothing where that would
/// change the implication query's answer or drop nothing. A conjunct is
/// covered when `from` carries it, or when
/// tlsf::formula_implies_syntactically proves that one live conjunct of the
/// same section of `from` implies it; those are counted in
/// ImplicationFilterStats::n_rule_covered.
///
/// The answer is unchanged when the two have the same semantics and the same
/// live INITIALLY, REQUIRE and ASSUME conjuncts. Every system section then
/// sits positively under the same premises on both sides: PRESET under θ_e,
/// ASSERT under `G` or, strict, as `ψ_s W !ψ_e` with one shared right-hand
/// side, and GUARANTEE under `(G ψ_e & φ_e)`. A conjunct `from` supplies
/// under a premise is one `dest` gets under the same premise, and `W`
/// distributes over a conjunction on its left, so `from & !dest` and
/// `from & !residual` hold on the same traces. The lowering of a section is
/// monotone in each conjunct (raw, under `G`, or left of `W`), so a conjunct
/// `from` implies is one `from` supplies under the same premise too.
std::optional<tlsf::Specification> tlsf_residual_destination(
    const tlsf::Specification& from, const tlsf::Specification& dest);
