#include "tlsf/mucs.hpp"

#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>

#include "config.hpp"
#include "driver_support.hpp"
#include "runner/atom_names.hpp"
#include "runner/spot.hpp"
#include "tlsf/document.hpp"
#include "tlsf/specification.hpp"

namespace {

constexpr SolverFlags k_flags{SolverFlags::Timeout::Ltlsynt, false};

void print_usage(const char* prog) {
    std::cerr
        << "Usage: " << prog
        << " [--timeout S] [--no-spot-server] <spec.tlsf|spec.spectra>\n"
        << "\n"
        << "Extracts a minimal unrealizable core (MUC) from an unrealizable\n"
        << "basic-TLSF (.tlsf) or Spectra (.spectra) specification. A\n"
        << "Spectra file is read as TLSF, through the native importer. The\n"
        << "core is the smallest subset of the guarantee-side sections\n"
        << "(PRESET, ASSERT, GUARANTEE) that stays unrealizable against the\n"
        << "full, unchanged environment side. Prints REALIZABLE\n"
        << "(no core) when the input is already realizable.\n"
        << "Exits 0 on success, 1 on error. A subset probe that runs out of\n"
        << "--timeout reads as unrealizable and marks the core provisional.\n"
        << "\n"
        << solver_flags_usage(k_flags)
        << "  --version    Print the git commit this binary was built from.\n";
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
    std::optional<std::string> spec_path;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        if (const std::optional<bool> read =
                read_solver_flag(argc, argv, i, solvers, k_flags)) {
            if (!*read) {
                return 1;
            }
        } else if (!spec_path.has_value()) {
            spec_path = argv[i];
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }
    if (!spec_path.has_value()) {
        print_usage(argv[0]);
        return 1;
    }

    const std::string path = *spec_path;
    if (!tlsf::is_document(path)) {
        std::cerr << path
                  << ": expected a .tlsf or .spectra file (FRETISH JSON is not "
                     "supported by mucs)\n";
        return 1;
    }

    const std::optional<tlsf::Specification> loaded = load_tlsf_or_report(path);
    if (!loaded.has_value()) {
        return 1;
    }
    const tlsf::Specification& spec = *loaded;

    // Before the first query: ltlsynt reads an unmatched --ins as an output,
    // so an unsafe name here would answer about a different specification.
    if (const std::optional<std::string> unsafe =
            runner::first_unsafe_atom_name(spec.m_inputs, spec.m_outputs)) {
        std::cerr << path << ": " << *unsafe << "\n";
        return 1;
    }

    // extract_muc asks ltlsynt once per subset probe.
    start_offline_solvers(solvers);
    RealizabilityChecker& checker = global_real_checker();
    const std::optional<bool> realizable = checker.check_realizability_ltl(
        spec.to_game_ltl(), spec.m_inputs, spec.m_outputs);
    // Undecided is an error, not a licence to extract: extract_muc asserts an
    // unrealizable input, and every oracle call inside it would face the same
    // budget that just ran out.
    if (!realizable.has_value()) {
        std::cerr << path << ": ltlsynt timed out, realizability undecided\n";
        return 1;
    }
    if (*realizable) {
        std::cout << "REALIZABLE (no core)\n";
        return 0;
    }

    const tlsf::MinimalUnrealizableCore muc = tlsf::extract_muc(spec);
    const std::size_t n_guarantee_side =
        spec.m_preset.size() + spec.m_assert.size() + spec.m_guarantee.size();
    if (muc.n_undecided > 0) {
        // The input was decided above, but a subset probe need not be: the
        // core below rests on probes that ran out of budget, so it is reported
        // as provisional rather than as a core.
        std::cerr << path << ": " << muc.n_undecided
                  << " subset probe(s) undecided; the core below is "
                     "provisional\n";
    }
    std::cout << "core: " << muc.formulae.size() << " of " << n_guarantee_side
              << " guarantee-side formulae\n";
    for (const tlsf::CoreFormula& entry : muc.formulae) {
        std::cout << "[" << tlsf::section_name(entry.section_id) << "] "
                  << entry.formula.to_string() << "\n";
    }
    return 0;
}
