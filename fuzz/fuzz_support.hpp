// Shared pieces of the libFuzzer targets that test PEREDUR's own code: a byte
// reader that never runs dry, a propositional formula generator, and an LTL
// decision through ltlfilt that reports an undecided call instead of folding
// it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>

#include "runner/ltlfilt.hpp"
#include "runner/process.hpp"

namespace fuzz {

// Turns fuzzer-provided bytes into bounded choices. Reading past the end of
// the input yields 0, so every byte sequence, however short, decodes to a
// well-formed case.
class ByteConsumer {
   public:
    ByteConsumer(const std::uint8_t* data, std::size_t size)
        : m_data(data), m_size(size) {}

    // Returns a value in [0, bound). bound must be > 0.
    std::uint32_t next(std::uint32_t bound) {
        const std::uint8_t byte = m_pos < m_size ? m_data[m_pos++] : 0;
        return static_cast<std::uint32_t>(byte) % bound;
    }

   private:
    const std::uint8_t* m_data;
    std::size_t m_size;
    std::size_t m_pos = 0;
};

// A propositional formula over the atoms p, q and r, nested at most `depth`
// levels, in a spelling both Formula and SPOT parse.
inline std::string generate_formula(ByteConsumer& bytes, int depth) {
    static const std::array<const char*, 3> atoms = {"p", "q", "r"};
    if (depth <= 0 || bytes.next(3) == 0) {
        const std::uint32_t choice = bytes.next(5);
        if (choice == 3) {
            return "true";
        }
        if (choice == 4) {
            return "false";
        }
        return atoms[bytes.next(3)];
    }
    const std::string lhs = generate_formula(bytes, depth - 1);
    switch (bytes.next(5)) {
        case 0:
            return "!(" + lhs + ")";
        case 1:
            return "(" + lhs + ") & (" + generate_formula(bytes, depth - 1) +
                   ")";
        case 2:
            return "(" + lhs + ") | (" + generate_formula(bytes, depth - 1) +
                   ")";
        case 3:
            return "(" + lhs + ") -> (" + generate_formula(bytes, depth - 1) +
                   ")";
        default:
            return "(" + lhs + ") <-> (" + generate_formula(bytes, depth - 1) +
                   ")";
    }
}

enum class Decision : std::uint8_t { Valid, Invalid, Undecided };

// Whether the LTL formula `ltl` is valid, decided by asking ltlfilt whether
// its negation is satisfiable. The formula goes on stdin, as every formula
// reaching a tool does. ltlfilt exits 0 when it prints a formula (the negation
// is satisfiable), 1 when it prints none, and 2 on an error. No budget: the
// formulae the targets build decide in milliseconds, and folding a timeout
// into either answer would hide a case.
inline Decision decide_valid(const std::string& ltl) {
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
