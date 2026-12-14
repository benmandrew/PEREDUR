#pragma once

/// @file
/// The `[psp]` section: the PSP-only rewrite arms.

/// PSP-only mutation arms (`[psp]`).
struct PspConfig {
    /// PSP-mode mutation: per-requirement probability of moving the pattern
    /// one covering edge along the pattern order of the scope's class.
    double p_pattern = 0.15;
    /// PSP-mode mutation: per-requirement probability of moving the scope
    /// one covering edge along the scope order of the pattern's cell.
    double p_scope_kind = 0.15;
    /// PSP-mode mutation: per-requirement probability of halving or doubling
    /// the count of a bounded pattern, or moving it to a donated count, in
    /// the direction of the move. Draws nothing on a pattern without one.
    double p_count = 0.15;
    /// PSP-mode mutation: per-requirement probabilities of rewriting P, S, Q,
    /// R, T and Z, each along its polarity under p_monotone. A field the
    /// requirement does not read draws nothing.
    double p_p = 0.5;
    double p_s = 0.5;
    double p_q = 0.15;
    double p_r = 0.15;
    double p_t = 0.5;
    double p_z = 0.5;
};
