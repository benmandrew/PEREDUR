#pragma once

/// @file spectra/seeding.hpp
/// @brief Single-constraint faults seeded into a realisable Spectra file, for
///        the SYNTECH seeded corpus. Each edit strengthens one guarantee at a
///        node of determinate polarity, weakens one assumption, moves either
///        sideways, or drops one assumption, and the mutant stays a GR(1)
///        Spectra file. See "Seeded faults" in docs/dev/spectra.md.

#include <cstddef>
#include <string>
#include <vector>

#include "tlsf/seeding.hpp"

namespace spectra {

/// One seeded fault of a Spectra file: the body of one `gar` or `asm`
/// replaced, or one `asm` dropped.
struct SeededEdit {
    /// Whether the edit drops an assumption.
    bool m_drop = false;
    /// Whether the edit is of an assumption: true for every drop.
    bool m_assumption = false;
    /// The constraint's position among the file's guarantees, or among its
    /// assumptions for an edit of an assumption, in file order.
    std::size_t m_slot = 0;
    /// The constraint's label, empty for an unnamed one.
    std::string m_name;
    /// The fault class. At a node in positive position: `drop-disjunct`,
    /// `drop-antecedent`, `narrow-literal` (`l` to `l & m`, `m` a literal
    /// over another variable of the pool) and, at the root, `justice-to-
    /// safety` (`GF p` to `G p`). At a node in negative position:
    /// `drop-conjunct` and `widen-literal` (`l` to `l | m`). At any node:
    /// `flip-literal`, `swap-signal` (a variable replaced by another of the
    /// pool of the same kind and type), `reverse-implication`,
    /// `change-value` (`x = V` to `x = W`, also under `!=`) and `drop-next`
    /// (`next(e)` to `e`). An assumption is in negative position, so it
    /// takes the classes of the same polarities with its root negative
    /// (`drop-conjunct` and `widen-literal` at the root, never
    /// `justice-to-safety`), the sideways classes, and `drop-assumption`.
    std::string m_edit;
    /// The constraint's body as printed before the edit: its kind word (none,
    /// `G` or `GF`) and its expression, fully parenthesised.
    std::string m_before;
    /// The body after the edit, printed the same way; empty for a drop.
    std::string m_after;
    /// How the mutant relates to the base, whichever side is edited: an
    /// assumption weakened makes it Stronger.
    tlsf::SeedRelation m_relation = tlsf::SeedRelation::Sideways;
};

/// Every single-constraint fault of the Spectra source @p text, in a fixed
/// order: each guarantee's (`guarantee_edits`), then the assumption drops.
/// The in-place edits of an assumption are left out; `assumption_edits`
/// gives them.
/// @throws std::invalid_argument on a file the reader refuses
///         (spectra::Unsupported derives from it).
std::vector<SeededEdit> seeded_edits(const std::string& text);

/// The number of guarantees (`gar` constraints) in @p text.
std::size_t guarantee_count(const std::string& text);

/// The faults of guarantee @p slot of @p text, each node in pre-order.
///
/// A literal is a Boolean variable or define, possibly negated, or a
/// comparison `x = V` or `x != V` of a scalar enumeration or integer variable
/// (or `next(x)`) with a value of its domain. The pool of an initial
/// guarantee is the system-side variables (`sys`, `aux`); that of a safety
/// or justice guarantee adds the `env` ones. A node under `<->`, `xor`, a
/// comparison, arithmetic or a call to a predicate or pattern has no
/// polarity and takes only the sideways classes, so a pattern-call guarantee
/// is edited only in its arguments, sideways. Quantifier bodies and array
/// cells are not edited, and monitors, defines, predicate and pattern
/// bodies are never touched. An edit that leaves the body unchanged,
/// repeats an earlier edit of it, or equals another guarantee is left out.
/// Every edit only removes `next`, so the body stays a GR(1) constraint of
/// its kind.
std::vector<SeededEdit> guarantee_edits(const std::string& text,
                                        std::size_t slot);

/// One `drop-assumption` fault for each assumption of @p text.
std::vector<SeededEdit> assumption_drops(const std::string& text);

/// The number of assumptions (`asm` constraints) in @p text.
std::size_t assumption_count(const std::string& text);

/// The faults of assumption @p slot of @p text: its in-place edits, each node
/// in pre-order, then its `drop-assumption`.
///
/// The body is seeded as a guarantee's is, but with its root in negative
/// position, so each class either weakens the assumption, which makes the
/// specification stronger, or moves it sideways. A class that only
/// strengthens an assumption, such as `drop-disjunct` at its root or
/// `justice-to-safety`, makes the specification weaker, so it cannot make
/// a realisable base unrealisable, and is not offered. The `m` of
/// `widen-literal` and `narrow-literal` is a literal over an `env`
/// variable, and `swap-signal` swaps an `env` variable for another, or a
/// system variable outside `next` in a safety or justice assumption for
/// another of its kind. No edit adds `next`, so an edited assumption reads
/// no system variable under `next`, and an initial one reads none.
std::vector<SeededEdit> assumption_edits(const std::string& text,
                                         std::size_t slot);

/// @p text with @p edit applied: the edited body of the guarantee or
/// assumption spliced over the original one, or the assumption's text
/// removed, so that the rest of the file, comments included, is kept as
/// written.
/// @throws std::invalid_argument when @p text does not hold the constraint
///         @p edit was made from.
std::string apply_seeded_edit(const std::string& text, const SeededEdit& edit);

}  // namespace spectra
