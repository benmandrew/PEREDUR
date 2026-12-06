// Shared pieces of the libFuzzer targets that test PEREDUR's own code: a byte
// reader that never runs dry, a propositional formula generator, and an LTL
// decision through ltlfilt that reports an undecided call instead of folding
// it.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"
#include "runner/spot.hpp"

namespace fuzz {

// Turns fuzzer-provided bytes into bounded choices. Reading past the end of
// the input yields 0, so every byte sequence, however short, decodes to a
// well-formed case.
class ByteConsumer {
   public:
    ByteConsumer(const std::uint8_t* data, std::size_t size)
        : m_data(data), m_size(size) {}

    // Returns a value in [0, bound). bound must be > 0. One byte for a bound
    // up to 256, two above it, so a wide choice is not cut to 256 values.
    std::uint32_t next(std::uint32_t bound) {
        std::uint32_t value = byte();
        if (bound > 256) {
            value = (value << 8) | byte();
        }
        return value % bound;
    }

    bool exhausted() const { return m_pos >= m_size; }

    // How many of k_atoms the generators draw from in this case. A case draws
    // it once, from its own bytes, so an input carries its size and
    // reproduces alone; raising a target's cap changes how old inputs decode.
    void draw_atom_count(std::size_t low, std::size_t high) {
        m_atoms = low + next(static_cast<std::uint32_t>(high - low + 1));
    }
    std::size_t atoms() const { return m_atoms; }

    // The odds, 1 in `propositional` and 1 in `temporal`, that a generator
    // stops at a level. A depth cap alone barely moves the size: at the
    // default odds most formulae stop well short of it.
    void set_stop_odds(std::uint32_t propositional, std::uint32_t temporal) {
        m_stop_propositional = propositional;
        m_stop_temporal = temporal;
    }
    std::uint32_t stop_propositional() const { return m_stop_propositional; }
    std::uint32_t stop_temporal() const { return m_stop_temporal; }

   private:
    std::uint32_t byte() { return m_pos < m_size ? m_data[m_pos++] : 0; }

    const std::uint8_t* m_data;
    std::size_t m_size;
    std::size_t m_pos = 0;
    std::size_t m_atoms = 4;
    std::uint32_t m_stop_propositional = 3;
    std::uint32_t m_stop_temporal = 4;
};

// The atoms the generators draw from, the first ByteConsumer::atoms() of
// them. None is a FRET keyword, an uppercase name or the fresh mode `m`
// (see src/runner/atom_names.hpp).
inline constexpr std::array<const char*, 10> k_atoms = {
    "p", "q", "r", "w", "v", "y", "s", "t", "z", "k"};

// A propositional formula over the first `n_atoms` of k_atoms (0: the case's
// ByteConsumer::atoms()), nested at most `depth` levels, in a spelling both
// Formula and Spot parse. Each level stops with probability 1/3, so the depth
// is drawn from the input and `depth` only caps it
// (ByteConsumer::set_stop_odds).
inline std::string generate_formula(ByteConsumer& bytes, int depth,
                                    std::size_t n_atoms = 0) {
    if (n_atoms == 0) {
        n_atoms = bytes.atoms();
    }
    if (depth <= 0 || bytes.next(bytes.stop_propositional()) == 0) {
        const std::uint32_t choice =
            bytes.next(static_cast<std::uint32_t>(n_atoms) + 2);
        if (choice == n_atoms) {
            return "true";
        }
        if (choice == n_atoms + 1) {
            return "false";
        }
        return k_atoms[choice];
    }
    const std::string lhs = generate_formula(bytes, depth - 1, n_atoms);
    switch (bytes.next(5)) {
        case 0:
            return "!(" + lhs + ")";
        case 1:
            return "(" + lhs + ") & (" +
                   generate_formula(bytes, depth - 1, n_atoms) + ")";
        case 2:
            return "(" + lhs + ") | (" +
                   generate_formula(bytes, depth - 1, n_atoms) + ")";
        case 3:
            return "(" + lhs + ") -> (" +
                   generate_formula(bytes, depth - 1, n_atoms) + ")";
        default:
            return "(" + lhs + ") <-> (" +
                   generate_formula(bytes, depth - 1, n_atoms) + ")";
    }
}

// An LTL formula over the first `n_atoms` of k_atoms (0: the case's
// ByteConsumer::atoms()), with every temporal operator Formula knows
// (X F G U R W), nested at most `depth` levels, in a spelling both Formula and
// Spot parse.
inline std::string generate_ltl(ByteConsumer& bytes, int depth,
                                std::size_t n_atoms = 0) {
    if (n_atoms == 0) {
        n_atoms = bytes.atoms();
    }
    if (depth <= 0 || bytes.next(bytes.stop_temporal()) == 0) {
        return generate_formula(bytes, 0, n_atoms);
    }
    const std::string lhs = generate_ltl(bytes, depth - 1, n_atoms);
    const auto binary = [&](const char* op) {
        return "(" + lhs + ") " + op + " (" +
               generate_ltl(bytes, depth - 1, n_atoms) + ")";
    };
    switch (bytes.next(11)) {
        case 0:
            return "!(" + lhs + ")";
        case 1:
            return binary("&");
        case 2:
            return binary("|");
        case 3:
            return binary("->");
        case 4:
            return binary("<->");
        case 5:
            return "X(" + lhs + ")";
        case 6:
            return "F(" + lhs + ")";
        case 7:
            return "G(" + lhs + ")";
        case 8:
            return binary("U");
        case 9:
            return binary("R");
        default:
            return binary("W");
    }
}

// Sends every Spot call through the fork server, which answers in about a
// fifth of an exec's time and keeps the fork out of this ASan process
// ("Spot fork server" in docs/dev/performance.md). PEREDUR_FUZZ_SPOT_SERVER=0
// runs the tools as execs instead. Called once, from the first decision.
inline void use_spot_server() {
    static const bool k_on = [] {
        const char* env = std::getenv("PEREDUR_FUZZ_SPOT_SERVER");
        const bool wanted = env == nullptr || std::string(env) != "0";
        return configure_spot_server(wanted);
    }();
    (void)k_on;
}

// NoVerdict is a decision Spot declined to make: past k_decide_budget, or over
// its acceptance-set limit. Every caller skips the check, as no verdict is not
// a refutation.
enum class Decision : std::uint8_t { Valid, Invalid, Undecided, NoVerdict };

// The longest one decision may take. A whole-specification implication over
// long inputs and several slots can keep ltlfilt busy for minutes, which
// libFuzzer would report as a timeout of the target; past this budget the
// claim is left unchecked instead, as no verdict is not a refutation.
inline constexpr std::chrono::milliseconds k_decide_budget{10000};

// Whether the LTL formula `ltl` is valid, decided by asking ltlfilt whether
// its negation is satisfiable. The formula goes on stdin, as every formula
// reaching a tool does. ltlfilt exits 0 when it prints a formula (the negation
// is satisfiable), 1 when it prints none, and 2 on an error. A decision that
// overruns k_decide_budget, or a formula needing more acceptance sets than
// Spot's compile-time limit of 32, is NoVerdict.
inline Decision decide_valid(const std::string& ltl) {
    use_spot_server();
    const ProcessResult result = execute_and_capture_with_input(
        {ltlfilt_path(), "--satisfiable", "-F", "-"}, "!(" + ltl + ")\n",
        k_decide_budget);
    if (result.m_timed_out) {
        return Decision::NoVerdict;
    }
    if (result.m_exit_code == 2 &&
        result.m_output.find("Too many acceptance sets used") !=
            std::string::npos) {
        return Decision::NoVerdict;
    }
    switch (result.m_exit_code) {
        case 0:
            return Decision::Invalid;
        case 1:
            return Decision::Valid;
        default:
            std::cerr << "ltlfilt exit " << result.m_exit_code << ": "
                      << result.m_output << "\n";
            return Decision::Undecided;
    }
}

}  // namespace fuzz
