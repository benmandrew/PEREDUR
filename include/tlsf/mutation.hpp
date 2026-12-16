#pragma once

/// @file mutation.hpp
/// @brief Mutation operator for tlsf::Specification: rewrites one section
///        formula, either preserving its temporal skeleton or (following
///        Brizzio et al.) restructuring its temporal operators.

#include <string>
#include <vector>

#include "genetic/monotone.hpp"
#include "genetic/random_source.hpp"
#include "prop_formula.hpp"
#include "tlsf/specification.hpp"

struct Config;

template <typename Spec>
struct ParentContextT;

/// Mutates @p spec by rewriting exactly one section formula. The assumption
/// side (INITIALLY, REQUIRE, ASSUME) is chosen with probability
/// `cfg.tlsf.mutation.p_assumption` and the guarantee side (PRESET, ASSERT,
/// GUARANTEE) with the complement. The chosen side falls back to the other when
/// it holds no formulae, then one formula is drawn uniformly across that side's
/// non-empty sections. With probability `cfg.tlsf.mutation.p_temporal` the
/// chosen formula is rewritten by the temporal-structure mutation (Brizzio et
/// al.'s node rules applied at one uniformly drawn node, which may insert,
/// drop, or swap X/F/G/U/R/W nodes); otherwise only its propositional subtrees
/// are rewritten and the temporal operator skeleton is preserved.
/// Assumption-side mutations draw atoms from inputs ∪ outputs, as
/// guarantee-side ones do, an initial condition keeping to its own side's
/// signals. If no mutable formula exists the specification is returned
/// unchanged.
///
/// With probability `cfg.mutation.p_monotone` the chosen formula takes a
/// monotone rewrite (monotone_rewrite) instead of either of those two, its
/// direction drawn as a fair coin.
///
/// With probability `cfg.mutation.p_add_assumption` the operator instead
/// appends a new environment assumption to the ASSUME section (an unconditional
/// `G F <input>` fairness property, or a conditional `G(c -> o <input>)` whose
/// guard may be an output — see tlsf_add_assumption in the .cpp). With
/// probability `cfg.tlsf.mutation.p_clone_assumption` that appended assumption
/// is instead a copy of an existing live ASSUME conjunct, which later
/// generations mutate; the template stands in when there is nothing live to
/// copy. With no input the template has nothing to oblige, so the copy is
/// made on every call, and with nothing to copy either the action is not
/// offered and costs no draw.
///
/// Under `cfg.mutation.blame_targeted_slots`, @p parent narrows the formulae
/// the slot draw picks from, after the side is drawn and without a draw of its
/// own. An unrealizable parent's guarantee side keeps the conjuncts its MRS
/// walk refused, and its assumption side keeps every live conjunct. Under
/// `cfg.mutation.blame_realizable`, a realizable parent keeps the conjuncts
/// that differ from the original's in the same section and position, taking the
/// other side when the drawn one has none. A list left empty keeps the whole
/// side.
tlsf::Specification tlsf_mutate(
    const tlsf::Specification& spec, const RandomSource& random_source,
    const Config& cfg,
    const ParentContextT<tlsf::Specification>* parent = nullptr);

/// Simplifies each section formula's propositional subtrees in place via
/// Formula::simplify(), which leaves any temporal nodes (and therefore the
/// temporal skeleton) intact. Returns the simplified specification.
///
/// A locked conjunct (`SectionEntry::m_locked`, the counterpart of FRETISH's
/// Requirement::m_weakenable) is left as it is, as tlsf_mutate and
/// tlsf_crossover leave it.
tlsf::Specification tlsf_simplify(tlsf::Specification spec);
