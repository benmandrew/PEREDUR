// Shared pieces of the libFuzzer targets that test PEREDUR's own code: a byte
// reader that never runs dry, a propositional formula generator, and an LTL
// decision through ltlfilt that reports an undecided call instead of folding
// it.
#pragma once

#include <array>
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

   private:
    std::uint32_t byte() { return m_pos < m_size ? m_data[m_pos++] : 0; }

    const std::uint8_t* m_data;
    std::size_t m_size;
    std::size_t m_pos = 0;
};

// The atoms the generators draw from. Four, so a formula can mention an atom
// that a three-atom rule table forgot; none is a FRET keyword or starts with
// an LTL operator letter (see src/runner/atom_names.hpp).
inline constexpr std::array<const char*, 4> k_atoms = {"p", "q", "r", "w"};

// A propositional formula over the first `n_atoms` of k_atoms, nested at most
// `depth` levels, in a spelling both Formula and Spot parse.
inline std::string generate_formula(ByteConsumer& bytes, int depth,
                                    std::size_t n_atoms = k_atoms.size()) {
    if (depth <= 0 || bytes.next(3) == 0) {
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

// An LTL formula over the first `n_atoms` of k_atoms, with every temporal
// operator Formula knows (X F G U R W), nested at most `depth` levels, in a
// spelling both Formula and Spot parse.
inline std::string generate_ltl(ByteConsumer& bytes, int depth,
                                std::size_t n_atoms = k_atoms.size()) {
    if (depth <= 0 || bytes.next(4) == 0) {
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

enum class Decision : std::uint8_t { Valid, Invalid, Undecided };

// Whether the LTL formula `ltl` is valid, decided by asking ltlfilt whether
// its negation is satisfiable. The formula goes on stdin, as every formula
// reaching a tool does. ltlfilt exits 0 when it prints a formula (the negation
// is satisfiable), 1 when it prints none, and 2 on an error. No budget: the
// formulae the targets build decide in milliseconds, and folding a timeout
// into either answer would hide a case.
inline Decision decide_valid(const std::string& ltl) {
    use_spot_server();
    const ProcessResult result = execute_and_capture_with_input(
        {ltlfilt_path(), "--satisfiable", "-F", "-"}, "!(" + ltl + ")\n");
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
