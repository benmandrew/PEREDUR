#pragma once

/// @file reader.hpp
/// @brief Reads a Spectra specification into a tlsf::Specification under the
///        strict GR(1) semantics. See docs/dev/spectra.md.

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "prop_formula.hpp"
#include "tlsf/specification.hpp"

namespace spectra {

/// A Spectra construct the reader recognises but does not lower, such as
/// `counter` or a library pattern with no LTL. Its message starts
/// `unsupported: `.
class Unsupported : public std::invalid_argument {
   public:
    explicit Unsupported(const std::string& what)
        : std::invalid_argument("unsupported: " + what) {}
};

/// The number of TLSF sections, in the order `Reading::m_labels` holds them:
/// INITIALLY, PRESET, REQUIRE, ASSUME, ASSERT, GUARANTEE.
inline constexpr std::size_t k_n_sections = 6;

/// A Spectra file read into TLSF sections.
struct Reading {
    /// `Mealy,Strict`, with every encoding conjunct the reader added
    /// (system domain constraints, monitors, past-operator definitions)
    /// locked.
    tlsf::Specification m_spec;
    /// For each section, the Spectra name of each entry, parallel to the
    /// section: the constraint's own name, empty for an unnamed one, or the
    /// encoding it defines (`domain:<var>`, `monitor:<name>`, `past:<atom>`).
    std::array<std::vector<std::string>, k_n_sections> m_names;
};

/// Reads Spectra source text. Each `env` variable becomes inputs and every
/// other variable outputs, bit-blasted with a log encoding; each constraint
/// goes in the section its side and kind give it; the past operators read
/// fresh input atoms with locked definitions. `import` of anything but the
/// Dwyer pattern library is refused.
///
/// @param text  The `.spectra` source.
/// @param title The specification's title, usually the file's stem.
/// @throws Unsupported on a construct the reader does not lower, and
///         std::invalid_argument on text it cannot read.
Reading read(const std::string& text, const std::string& title);

/// Answers whether an LTL formula is satisfiable, or nullopt when it cannot
/// tell.
using SatisfiabilityOracle = std::function<std::optional<bool>(const Formula&)>;

/// Removes every entry of @p reading that is valid on its own, and returns
/// the label of each (`<section>:<name>`, or `<section>:#<position>` for an
/// unnamed entry, counted from 1). A valid guarantee makes the vacuity filter
/// discard every candidate that keeps it, and a valid assumption constrains
/// nothing; under the strict semantics a valid REQUIRE or ASSERT conjunct
/// holds at every step, so dropping it changes neither side's invariant. An
/// entry over the current and next states is asked about as a Boolean
/// formula (`state_abstraction`); an entry the oracle cannot decide is kept.
std::vector<std::string> drop_valid(Reading& reading,
                                    const SatisfiabilityOracle& satisfiable);

/// @p formula as a propositional formula, when it is `phi` or `G phi` with
/// phi a Boolean combination of atoms under `X` chains: `X^k a` becomes the
/// atom `a__x<k>`. Such a formula is valid exactly when the result is, since
/// any assignment to the `X^k a` is met by some word at position 0. Nullopt
/// for any other formula.
std::optional<Formula> state_abstraction(const Formula& formula);

}  // namespace spectra
