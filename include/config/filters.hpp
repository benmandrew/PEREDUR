#pragma once

/// @file
/// The `[filters]` section: the offspring filters, the final implication filter
/// and the output climb.

#include <cstddef>

#include "config/enums.hpp"

/// Filters and the output climb (`[filters]`).
struct FilterConfig {
    bool run_implication = true;
    /// What the final implication filter means by one specification implying
    /// another (see ImplicationOrder). Pair since 2026-12-04.
    ImplicationOrder implication_order = ImplicationOrder::Pair;
    /// Drop each candidate carrying a guarantee that holds on every trace its
    /// own assumptions admit: a gutted repair the assumption-free vacuity test
    /// passes. Per generation and at the output gate.
    bool assumption_vacuity = true;
    /// Strengthen each gated repair towards the original before the final
    /// filters, one proved step at a time, keeping a step only where the
    /// result still passes the output gate.
    bool climb_output = true;
    /// Climbs per repair under climb_output. The first tries the steps in slot
    /// order and each later one under a fixed pseudo-random step priority of
    /// its own (order_steps in `genetic/climb.hpp`); every distinct result
    /// goes on to the final filters. None draws a random number.
    std::size_t climb_orders = 1;
    /// Under climb_output, a round in which no step passes goes on to Site
    /// steps, which move one formula field part of the way to its target at a
    /// subformula (`genetic/formula_sites.hpp`): FRETISH condition and
    /// response, PSP P to Z, and TLSF section formulae.
    bool climb_formula_sites = false;
    /// FRETISH only: after deduplication, drop each offspring proved stronger
    /// than a parent that an unrealizable query already asked proves
    /// unrealizable (RealizabilityChecker::proved_unrealizable). Off, nothing
    /// is recorded and no stage runs.
    bool parent_verdict = false;
};
