// symgame: the symbolic realizability backend's tool. The query arrives on
// stdin in the format symgame.cpp describes; src/runner/symbolic.cpp is the
// only client.
//
// Answer, on stdout: REALIZABLE or UNREALIZABLE with exit 0, or
// "UNSUPPORTED <index> <reason>" with exit 2. A malformed query exits 1, and
// a BuDDy error exits 3, each with the reason on stderr. The client reads any
// other outcome, a crash included, as no answer.
//
// `symgame --witness` reads one LTL formula instead and answers
// "SAT <loop> <positions>" with exit 0, followed by one line per position
// naming the atoms true there, or UNKNOWN with exit 2 (witness.hpp).
//
// Every exit is std::_Exit: the work is done, and tearing Spot down costs time.
#include <bddx.h>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <spot/tl/parse.hh>

#include "symgame.hpp"
#include "witness.hpp"

namespace {

constexpr int k_exit_malformed = 1;
constexpr int k_exit_unsupported = 2;
constexpr int k_exit_bdd_error = 3;

// BuDDy reports an internal error, such as running out of nodes, through this
// hook. Exiting with a code of its own keeps such a run from ever being read as
// a verdict.
void on_bdd_error(int code) {
    std::cerr << "symgame: BuDDy error: " << bdd_errstring(code) << "\n";
    std::_Exit(k_exit_bdd_error);
}

struct Mode {
    symgame::Options m_options;
    bool m_witness = false;
};

Mode parse_options(std::span<const char* const> args) {
    Mode mode;
    symgame::Options& options = mode.m_options;
    for (const std::string_view arg : args.subspan(1)) {
        if (arg == "--witness") {
            mode.m_witness = true;
        } else if (arg == "--no-simplify") {
            options.m_simplify = false;
        } else if (arg == "--verbose") {
            options.m_verbose = true;
        } else if (arg == "--help") {
            std::cout
                << "usage: symgame [--no-simplify] [--verbose] < query\n"
                   "       symgame --witness < formula\n"
                   "See tools/symgame/symgame.cpp for the query format.\n";
            std::_Exit(0);
        } else {
            std::cerr << "symgame: unknown argument " << arg << "\n";
            std::_Exit(k_exit_malformed);
        }
    }
    return mode;
}

[[noreturn]] void print_witness() {
    const std::string text{std::istreambuf_iterator<char>(std::cin), {}};
    const spot::parsed_formula parsed = spot::parse_infix_psl(text);
    if (!parsed.errors.empty()) {
        std::cerr << "symgame: cannot parse the formula\n";
        std::_Exit(k_exit_malformed);
    }
    const std::optional<symgame::Lasso> word = symgame::witness(parsed.f);
    if (!word) {
        std::cout << "UNKNOWN\n" << std::flush;
        std::_Exit(k_exit_unsupported);
    }
    std::cout << "SAT " << word->m_loop << " " << word->m_letters.size()
              << "\n";
    for (const auto& letter : word->m_letters) {
        const char* separator = "";
        for (const std::string& atom : letter) {
            std::cout << separator << atom;
            separator = " ";
        }
        std::cout << "\n";
    }
    std::cout << std::flush;
    std::_Exit(0);
}

}  // namespace

int main(int argc, const char* const argv[]) {
    const Mode mode =
        parse_options(std::span(argv, static_cast<std::size_t>(argc)));
    bdd_error_hook(on_bdd_error);
    try {
        if (mode.m_witness) {
            print_witness();
        }
        const symgame::Answer answer =
            symgame::decide(std::cin, mode.m_options);
        switch (answer.m_verdict) {
            case symgame::Verdict::Realizable:
                std::cout << "REALIZABLE\n" << std::flush;
                std::_Exit(0);
            case symgame::Verdict::Unrealizable:
                std::cout << "UNREALIZABLE\n" << std::flush;
                std::_Exit(0);
            case symgame::Verdict::Unsupported:
                std::cout << "UNSUPPORTED " << answer.m_index << " "
                          << answer.m_reason << "\n"
                          << std::flush;
                std::_Exit(k_exit_unsupported);
        }
    } catch (const std::exception& error) {
        std::cerr << "symgame: " << error.what() << "\n";
    }
    std::_Exit(k_exit_malformed);
}
