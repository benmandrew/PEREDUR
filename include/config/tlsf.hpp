#pragma once

/// @file
/// The `[tlsf.mutation]` section: the TLSF-only rewrite arms.

/// TLSF-only mutation arms (`[tlsf.mutation]`).
struct TlsfMutationConfig {
    /// TLSF-mode mutation: probability of mutating an assumption-side section
    /// (INITIALLY/REQUIRE/ASSUME) rather than a guarantee-side one
    /// (PRESET/ASSERT/GUARANTEE). The guarantee side takes the complement.
    double p_assumption = 0.3;
    /// TLSF-mode mutation: once a section formula has been chosen for
    /// rewriting, the probability of applying the temporal-structure mutation
    /// (which may insert, drop, or swap X/F/G/U/R/W operators, following
    /// Brizzio et al.) rather than the skeleton-preserving propositional
    /// rewrite. At 0 the temporal skeleton of existing formulae is never
    /// altered.
    double p_temporal = 0.2;
    /// TLSF-mode mutation: of the assumptions p_add_assumption appends, the
    /// fraction that are a copy of an existing live ASSUME conjunct rather
    /// than a fresh one built from the template. Ordinary mutation then edits
    /// the copy on later generations. The template emits at most seven nodes,
    /// far fewer than the assumption-shaped ideals, but it is the only form
    /// that can introduce a fairness property no existing assumption carries.
    /// Falls back to the template when the ASSUME section holds nothing live
    /// to copy.
    double p_clone_assumption = 0.25;
};

/// The TLSF-only sections (`[tlsf.*]`).
struct TlsfConfig {
    TlsfMutationConfig mutation;
};
