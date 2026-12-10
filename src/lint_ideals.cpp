// Lints hand-written ideal repairs against the invariants an ideal has to
// satisfy to be a meaningful target for `implies_ideal`.
//
// The metric counts a run as a success when it produces a repair equivalent to
// or stronger than some ideal. That makes an ideal useless in three distinct
// ways, none of which shows up as an error anywhere else:
//
//   - It is not a weakening of its own spec. The framework emits only
//     weakenings, so `orig -> R` holds for every repair R. If `R -> I` held
//     then `orig -> I` would follow, so an ideal the original does not imply
//     can never be implied by any repair. implies_ideal is 0 by construction.
//   - It is outside the image of the genetic operators. evolve.cpp seeds the
//     whole population with copies of the original, and src/tlsf/mutation.cpp
//     moves guarantee-section conjunct counts one way only: tlsf_remove_
//     guarantee deletes one (down to a floor of one), nothing adds. INITIALLY
//     and REQUIRE are never appended to; only ASSUME grows, via
//     tlsf_add_assumption. An ideal that adds a guarantee or a REQUIRE is
//     unreachable no matter how long the search runs.
//   - It is degenerate: unrealisable, ill-separated, or carrying a
//     trivially-true guarantee. The first can never be produced; the other two
//     are screened out of the search's own output, so an ideal failing them
//     asks the search for something it is built to discard.
//
// A fourth outcome is redundancy rather than uselessness. Where one ideal is
// strictly stronger than a sibling, the weaker one always governs -- implying
// the stronger implies the weaker too -- so the stronger cannot change the
// score. That is reported separately, since it costs nothing but measures
// nothing either.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "config/filters.hpp"
#include "driver_support.hpp"
#include "filter/implication_relation.hpp"
#include "filter/well_separation.hpp"
#include "psp/specification.hpp"
#include "requirement.hpp"
#include "runner/black.hpp"
#include "runner/spot.hpp"
#include "spec_format.hpp"
#include "tlsf/specification.hpp"

namespace {

void print_usage(const char* prog) {
    std::cerr
        << "Usage: " << prog
        << " [--order O] <subject-dir> [<subject-dir> ...]\n"
        << "\n"
        << "Lints the ideal repairs of one or more subjects. A subject\n"
        << "directory holds a spec.tlsf, spec.spectra, spec.psp or spec.json\n"
        << "alongside a fixes/ directory of ideals, which is the layout under\n"
        << "examples/.\n"
        << "\n"
        << "Each ideal is checked for five properties:\n"
        << "  weakening   the spec implies the ideal under --order, so a "
           "repair\n"
        << "              can reach it\n"
        << "  realisable  ltlsynt can synthesise it\n"
        << "  separated   the system cannot force its own assumptions to "
           "fail\n"
        << "  nontrivial  no guarantee-side conjunct is valid\n"
        << "  reachable   it lies in the image of the genetic operators\n"
        << "\n"
        << "Ideals a sibling makes redundant are reported after the table.\n"
        << "Exits 0 when every ideal passes, 1 when any check fails, and 2\n"
        << "on a usage or load error.\n"
        << "\n"
        << k_order_usage
        << "  --version  Print the git commit this binary was built from.\n";
}

// One ideal's verdict. Each check is tri-state: an undecided solver query is
// neither a pass nor a failure, and collapsing it either way would repeat the
// mistake this tool exists to catch.
struct Verdict {
    std::string name;
    std::optional<bool> weakening;
    std::optional<bool> realisable;
    std::optional<bool> separated;
    std::optional<bool> nontrivial;
    bool reachable = true;
    std::string unreachable_reason;
};

// Prints a check as pass, fail, or "?" for undecided. Undecided never counts
// as a failure for the exit status, but it is never silently a pass either.
const char* mark(std::optional<bool> value) {
    if (!value.has_value()) {
        return "?";
    }
    return *value ? "ok" : "FAIL";
}

bool failed(std::optional<bool> value) { return value.has_value() && !*value; }

// The genetic operators can shrink the guarantee side (PRESET, ASSERT,
// GUARANTEE) by deleting a conjunct, but never grow it, and never append to
// INITIALLY or REQUIRE; ASSUME is the one section tlsf_add_assumption can grow.
// Since the seed population is copies of the original, an ideal whose section
// counts fall outside those bounds cannot be produced by any sequence of
// mutations and crossovers.
//
// Deletion arrived with p_remove_guarantee. The bound is on what the operators
// can express rather than on what one configuration turns on, so this reports
// an ideal as reachable whichever probability the run that scores it uses,
// including zero.
void check_reachable(const tlsf::Specification& spec,
                     const tlsf::Specification& ideal, Verdict& verdict) {
    const std::size_t spec_guarantees =
        spec.m_preset.size() + spec.m_assert.size() + spec.m_guarantee.size();
    const std::size_t ideal_guarantees = ideal.m_preset.size() +
                                         ideal.m_assert.size() +
                                         ideal.m_guarantee.size();
    const std::size_t spec_fixed =
        spec.m_initially.size() + spec.m_require.size();
    const std::size_t ideal_fixed =
        ideal.m_initially.size() + ideal.m_require.size();
    if (ideal_guarantees > spec_guarantees) {
        verdict.reachable = false;
        verdict.unreachable_reason = "guarantee conjuncts " +
                                     std::to_string(spec_guarantees) + " -> " +
                                     std::to_string(ideal_guarantees) +
                                     ", but no operator adds to a "
                                     "guarantee section";
        return;
    }
    // Removal stops at one: a specification with nothing left to guarantee is
    // realizable by doing nothing, so the operator refuses the last conjunct.
    if (ideal_guarantees == 0 && spec_guarantees > 0) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "every guarantee conjunct deleted, but removal keeps the last one";
        return;
    }
    if (ideal_fixed != spec_fixed) {
        verdict.reachable = false;
        verdict.unreachable_reason = "INITIALLY/REQUIRE conjuncts " +
                                     std::to_string(spec_fixed) + " -> " +
                                     std::to_string(ideal_fixed) +
                                     ", but only ASSUME can gain a conjunct";
        return;
    }
    if (ideal.m_assume.size() < spec.m_assume.size()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "ASSUME conjuncts " + std::to_string(spec.m_assume.size()) +
            " -> " + std::to_string(ideal.m_assume.size()) +
            ", but no operator removes one";
    }
}

// The FRETISH counterpart. mutate_specification's requirement list moves the
// same way — removal can shrink the guarantee list, nothing grows it — so a
// larger guarantee count is the analogous obstruction. The model carries only
// condition, response and timing (requirement.hpp:82), so scope and component
// changes are already outside what a loaded ideal can express and need no
// check here.
void check_reachable(const Specification& spec, const Specification& ideal,
                     Verdict& verdict) {
    if (ideal.m_guarantees.size() > spec.m_guarantees.size()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "guarantee requirements " +
            std::to_string(spec.m_guarantees.size()) + " -> " +
            std::to_string(ideal.m_guarantees.size()) +
            ", but no operator adds to the guarantee list";
        return;
    }
    if (ideal.m_guarantees.empty() && !spec.m_guarantees.empty()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "every guarantee requirement deleted, but removal keeps the last "
            "one";
        return;
    }
    if (ideal.m_assumptions.size() < spec.m_assumptions.size()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "assumption requirements " +
            std::to_string(spec.m_assumptions.size()) + " -> " +
            std::to_string(ideal.m_assumptions.size()) +
            ", but no operator removes one";
    }
}

// The PSP operators, like the FRETISH ones, never add a guarantee, remove
// the last one, or remove an assumption.
void check_reachable(const psp::Specification& spec,
                     const psp::Specification& ideal, Verdict& verdict) {
    if (ideal.m_guarantees.size() > spec.m_guarantees.size()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "guarantee requirements " +
            std::to_string(spec.m_guarantees.size()) + " -> " +
            std::to_string(ideal.m_guarantees.size()) +
            ", but no operator adds to the guarantee list";
        return;
    }
    if (ideal.m_guarantees.empty() && !spec.m_guarantees.empty()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "every guarantee requirement deleted, but removal keeps the last "
            "one";
        return;
    }
    if (ideal.m_assumptions.size() < spec.m_assumptions.size()) {
        verdict.reachable = false;
        verdict.unreachable_reason =
            "assumption requirements " +
            std::to_string(spec.m_assumptions.size()) + " -> " +
            std::to_string(ideal.m_assumptions.size()) +
            ", but no operator removes one";
    }
}

// A subject's display name. Shell globs like `examples/*/` expand with a
// trailing separator, and filename() on such a path is empty, so normalise
// before taking it or every heading prints blank.
std::string subject_name(const std::filesystem::path& dir) {
    const std::filesystem::path normalised = dir.lexically_normal();
    std::string name = normalised.filename().string();
    if (name.empty()) {
        name = normalised.parent_path().filename().string();
    }
    return name.empty() ? dir.string() : name;
}

// Ideal paths for a subject, sorted so the report order is stable across runs.
template <typename Spec>
std::vector<std::filesystem::path> ideal_paths(
    const std::filesystem::path& fixes) {
    std::vector<std::filesystem::path> paths;
    if (!std::filesystem::is_directory(fixes)) {
        return paths;
    }
    for (const auto& entry : std::filesystem::directory_iterator(fixes)) {
        if (SpecFormat<Spec>::accepts(entry.path())) {
            paths.push_back(entry.path());
        }
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

// Reports every ideal a sibling makes redundant. `implies_ideal` succeeds when
// some repair implies some ideal, so where A implies B the weaker B always
// governs and A cannot change the score. Equivalent pairs are duplication and
// are called out separately, since one of the two is simply dead weight.
// @p implies(i, j) is whether ideal i implies ideal j.
template <typename Implies>
void report_redundancy(const std::vector<std::string>& names,
                       const Implies& implies) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        for (std::size_t j = 0; j < names.size(); ++j) {
            if (i == j || !implies(i, j).value_or(false)) {
                continue;
            }
            if (implies(j, i).value_or(false)) {
                // Equivalent. Report once, from the lexicographically first.
                if (i < j) {
                    std::cout << "  " << names[i] << " is equivalent to "
                              << names[j] << "; one of the two is redundant\n";
                }
                continue;
            }
            std::cout << "  " << names[i] << " is strictly stronger than "
                      << names[j] << "; it cannot affect implies_ideal\n";
        }
    }
}

void print_row(const Verdict& verdict) {
    std::cout << "  " << std::left << std::setw(44) << verdict.name
              << std::setw(11) << mark(verdict.weakening) << std::setw(12)
              << mark(verdict.realisable) << std::setw(11)
              << mark(verdict.separated) << std::setw(11)
              << mark(verdict.nontrivial) << std::setw(11)
              << (verdict.reachable ? "ok" : "FAIL") << "\n";
    if (!verdict.reachable) {
        std::cout << "      unreachable: " << verdict.unreachable_reason
                  << "\n";
    }
}

void print_header() {
    std::cout << "  " << std::left << std::setw(44) << "IDEAL" << std::setw(11)
              << "weakening" << std::setw(12) << "realisable" << std::setw(11)
              << "separated" << std::setw(11) << "nontrivial" << std::setw(11)
              << "reachable" << "\n";
}

// Runs every check over one subject. Returns the number of failures.
template <typename Spec>
std::size_t lint_subject(const std::filesystem::path& dir,
                         const std::filesystem::path& spec_path,
                         SatisfiabilityChecker& sat, RealizabilityChecker& real,
                         ImplicationOrder order) {
    using Format = SpecFormat<Spec>;
    const Spec spec = Format::load(spec_path.string(), "cannot read file");
    const std::vector<std::filesystem::path> paths =
        ideal_paths<Spec>(dir / "fixes");
    if (paths.empty()) {
        std::cout << subject_name(dir) << ": no ideals\n";
        return 0;
    }
    std::cout << subject_name(dir) << " (" << paths.size() << " ideals)\n";
    print_header();

    // The specification first, then its ideals, in one relation: every
    // direction this subject asks goes out as one parallel batch.
    std::vector<Spec> specs{spec};
    std::vector<std::string> names;
    for (const auto& path : paths) {
        specs.push_back(Format::load(path.string(), "cannot read file"));
        names.push_back(path.filename().string());
    }
    const std::size_t n_specs = specs.size();
    std::vector<typename ImplicationRelation<Spec>::Direction> directions;
    for (std::size_t lhs = 0; lhs < n_specs; ++lhs) {
        for (std::size_t rhs = 1; rhs < n_specs; ++rhs) {
            directions.emplace_back(lhs, rhs);
        }
    }
    const std::vector<std::optional<bool>> verdicts =
        ImplicationRelation<Spec>(specs, sat, order).implies(directions);
    // Ideal i is specs[i + 1]; the specification is specs[0].
    const auto implies = [&verdicts, n_specs](std::size_t lhs,
                                              std::size_t rhs) {
        return verdicts[(lhs * (n_specs - 1)) + rhs - 1];
    };

    std::size_t failures = 0;
    for (std::size_t idx = 0; idx < names.size(); ++idx) {
        const Spec& ideal = specs[idx + 1];
        Verdict verdict;
        verdict.name = names[idx];
        verdict.weakening = implies(0, idx + 1);
        verdict.realisable = Format::realisable(ideal, real);
        verdict.separated = !specification_is_not_well_separated(ideal, real);
        verdict.nontrivial = !Format::has_valid_guarantee(ideal, sat);
        check_reachable(spec, ideal, verdict);
        print_row(verdict);
        failures += static_cast<std::size_t>(
            failed(verdict.weakening) || failed(verdict.realisable) ||
            failed(verdict.separated) || failed(verdict.nontrivial) ||
            !verdict.reachable);
    }
    report_redundancy(names, [&implies](std::size_t lhs, std::size_t rhs) {
        return implies(lhs + 1, rhs + 1);
    });
    return failures;
}

}  // namespace

// Only libc++'s allocation failures (length_error, bad_array_new_length) can
// escape, and terminating on them is intended.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv) {
    if (handle_info_flags(argc, argv, print_usage)) {
        return 0;
    }
    std::vector<std::string> dirs;
    ImplicationOrder order = FilterConfig{}.implication_order;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        const std::string arg(argv[i]);
        if (arg != "--order") {
            dirs.push_back(arg);
            continue;
        }
        if (!read_order_flag(argc, argv, i, order)) {
            return 2;
        }
    }
    if (dirs.empty()) {
        print_usage(argv[0]);
        return 2;
    }

    // Unlike compare and maximal, keeps the search's SPOT budget: the checks
    // ask what the search will be able to tell about each ideal.
    SatisfiabilityChecker& sat = start_offline_solvers(OfflineSolvers{});
    RealizabilityChecker& real = global_real_checker();

    std::size_t failures = 0;
    for (const std::string& name : dirs) {
        const std::filesystem::path dir(name);
        try {
            std::filesystem::path tlsf_spec = dir / "spec.tlsf";
            if (!std::filesystem::exists(tlsf_spec)) {
                tlsf_spec = dir / "spec.spectra";
            }
            const std::filesystem::path json_spec = dir / "spec.json";
            const std::filesystem::path psp_spec = dir / "spec.psp";
            if (std::filesystem::exists(tlsf_spec)) {
                failures += lint_subject<tlsf::Specification>(dir, tlsf_spec,
                                                              sat, real, order);
            } else if (std::filesystem::exists(psp_spec)) {
                failures += lint_subject<psp::Specification>(dir, psp_spec, sat,
                                                             real, order);
            } else if (std::filesystem::exists(json_spec)) {
                failures += lint_subject<Specification>(dir, json_spec, sat,
                                                        real, order);
            } else {
                std::cerr << name
                          << ": no spec.tlsf or spec.json (or spec.psp or "
                             "spec.spectra)\n";
                return 2;
            }
        } catch (const std::exception& exc) {
            std::cerr << name << ": " << exc.what() << "\n";
            return 2;
        }
    }
    std::cout << "\n" << failures << " ideal(s) failed at least one check\n";
    return failures == 0 ? 0 : 1;
}
