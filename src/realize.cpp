#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "driver_support.hpp"
#include "psp/ordered_language.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "runner/atom_names.hpp"
#include "runner/spot.hpp"
#include "serialisation.hpp"
#include "tlsf/document.hpp"
#include "tlsf/specification.hpp"

namespace {

constexpr SolverFlags k_flags{SolverFlags::Timeout::Ltlsynt, false};

void print_usage(const char* prog) {
    std::cerr
        << "Usage: " << prog
        << " [--timeout S] [--no-spot-server]"
           " <spec.json|spec.tlsf|spec.spectra|spec.psp> [...]\n"
        << "\n"
        << "Checks whether specification(s) are realisable. FRETISH JSON,\n"
        << "basic-TLSF (.tlsf), Spectra (.spectra) and PSP (.psp) inputs\n"
        << "are all accepted; the format is chosen from the file extension.\n"
        << "A Spectra file is read as TLSF, through the native importer.\n"
        << "Single file: prints REALIZABLE or UNREALIZABLE.\n"
        << "Multiple files: prints \"<path>: REALIZABLE\" or \"<path>: "
           "UNREALIZABLE\" per line.\n"
        << "Exits with status 0 on success, or status 1 on error.\n"
        << "\n"
        << "A query that runs out of --timeout is undecided and exits 1.\n"
        << "\n"
        << solver_flags_usage(k_flags)
        << "  --version    Print the git commit this binary was built from.\n";
}

std::optional<bool> check_tlsf_realizable(const std::string& path,
                                          RealizabilityChecker& checker) {
    const std::optional<tlsf::Specification> spec = load_tlsf_or_report(path);
    if (!spec.has_value()) {
        return std::nullopt;
    }
    try {
        // ltlsynt reads an unmatched --ins as an output, so an unsafe name
        // turns this tool's verdict into one about a different specification.
        if (const std::optional<std::string> unsafe =
                runner::first_unsafe_atom_name(spec->m_inputs,
                                               spec->m_outputs)) {
            std::cerr << path << ": " << *unsafe << "\n";
            return std::nullopt;
        }
        const std::optional<bool> realizable = checker.check_realizability_ltl(
            spec->to_game_ltl(), spec->m_inputs, spec->m_outputs,
            tlsf::specification_sides(*spec));
        if (!realizable.has_value()) {
            std::cerr << path
                      << ": ltlsynt timed out, realizability undecided\n";
        }
        return realizable;
    } catch (const std::exception& exc) {
        std::cerr << path << ": " << exc.what() << "\n";
        return std::nullopt;
    }
}

std::optional<bool> check_psp_realizable(const std::string& path, bool multi) {
    const std::string prefix = multi ? path + ": " : "";
    try {
        const psp::Specification spec = psp::load_specification(path);
        if (const std::optional<std::string> unsafe =
                runner::first_unsafe_atom_name(spec.m_in_atoms,
                                               spec.m_out_atoms)) {
            std::cerr << prefix << *unsafe << "\n";
            return std::nullopt;
        }
        const std::optional<bool> realizable = psp::check_realizability(spec);
        if (!realizable.has_value()) {
            std::cerr << prefix
                      << "ltlsynt timed out, realizability undecided\n";
        }
        return realizable;
    } catch (const std::exception& exc) {
        std::cerr << prefix << exc.what() << "\n";
        return std::nullopt;
    }
}

// Resolves a single path's realizability, dispatching on the extension.
// Returns nullopt (after printing the error) if the file cannot be loaded, or
// if ltlsynt hit its timeout: this tool reports what was decided, so undecided
// is an error rather than a verdict in either direction.
std::optional<bool> realize_one(const std::string& path,
                                RealizabilityChecker& checker, bool multi) {
    if (tlsf::is_document(path)) {
        return check_tlsf_realizable(path, checker);
    }
    if (std::filesystem::path(path).extension() == ".psp") {
        return check_psp_realizable(path, multi);
    }
    Specification spec;
    try {
        spec = load_specification(path);
    } catch (const std::exception& exc) {
        std::cerr << (multi ? path + ": " : "") << exc.what() << "\n";
        return std::nullopt;
    }
    if (const std::optional<std::string> unsafe =
            runner::first_unsafe_atom_name(environment_signals(spec),
                                           spec.m_out_atoms)) {
        std::cerr << (multi ? path + ": " : "") << *unsafe << "\n";
        return std::nullopt;
    }
    const std::optional<bool> realizable = checker.check_realizability(spec);
    if (!realizable.has_value()) {
        std::cerr << (multi ? path + ": " : "")
                  << "ltlsynt timed out, realizability undecided\n";
    }
    return realizable;
}

}  // namespace

// Only libc++'s allocation failures (length_error, bad_array_new_length) can
// escape, and terminating on them is intended.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, const char* const argv[]) {
    if (!has_program_name(argc, argv)) {
        return 1;
    }
    if (handle_info_flags(argc, argv, print_usage)) {
        return 0;
    }

    OfflineSolvers solvers;
    // One query per file: the store pays only across many.
    solvers.controller_reuse_min_guarantees = 0;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (const std::optional<bool> read =
                read_solver_flag(argc, argv, i, solvers, k_flags)) {
            if (!*read) {
                return 1;
            }
            continue;
        }
        paths.emplace_back(argv[i]);
    }
    if (paths.empty()) {
        print_usage(argv[0]);
        return 1;
    }
    // Where there is no server this warns and every call execs.
    start_offline_solvers(solvers);

    const bool multi = paths.size() > 1;
    RealizabilityChecker& checker = global_real_checker();

    for (const std::string& path : paths) {
        const std::optional<bool> realizable =
            realize_one(path, checker, multi);
        if (!realizable.has_value()) {
            return 1;
        }
        const char* result = *realizable ? "REALIZABLE" : "UNREALIZABLE";
        if (multi) {
            std::cout << path << ": " << result << "\n";
        } else {
            std::cout << result << "\n";
        }
    }
    return 0;
}
