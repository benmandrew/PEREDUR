// symgame: the symbolic realizability backend's tool. The query arrives on
// stdin in the format symgame.cpp describes; src/runner/symbolic.cpp is the
// only client.
//
// Answer, on stdout: REALIZABLE or UNREALIZABLE with exit 0, or
// "UNSUPPORTED <index> <reason>" with exit 2. A malformed query exits 1, and
// a BuDDy error exits 3, each with the reason on stderr. The client reads any
// other outcome, a crash included, as no answer.
//
// Every exit is std::_Exit: the work is done, and tearing Spot down costs time.
#include <bddx.h>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <span>
#include <string_view>

#include "symgame.hpp"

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

symgame::Options parse_options(std::span<const char* const> args) {
    symgame::Options options;
    for (const std::string_view arg : args.subspan(1)) {
        if (arg == "--no-simplify") {
            options.m_simplify = false;
        } else if (arg == "--verbose") {
            options.m_verbose = true;
        } else if (arg == "--help") {
            std::cout
                << "usage: symgame [--no-simplify] [--verbose] < query\n"
                   "See tools/symgame/symgame.cpp for the query format.\n";
            std::_Exit(0);
        } else {
            std::cerr << "symgame: unknown argument " << arg << "\n";
            std::_Exit(k_exit_malformed);
        }
    }
    return options;
}

}  // namespace

int main(int argc, const char* const argv[]) {
    const symgame::Options options =
        parse_options(std::span(argv, static_cast<std::size_t>(argc)));
    bdd_error_hook(on_bdd_error);
    try {
        const symgame::Answer answer = symgame::decide(std::cin, options);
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
