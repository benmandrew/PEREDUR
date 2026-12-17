#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>

#include "config.hpp"
#include "config/reference.hpp"
#include "config_io.hpp"
#include "crash/crash_handler.hpp"
#include "driver_support.hpp"
#include "repair/cli.hpp"
#include "repair/driver.hpp"
#include "repair/termination.hpp"
#include "thread_pool.hpp"

// Only libc++'s allocation failures (length_error, bad_array_new_length) can
// escape, and terminating on them is intended.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, const char* const argv[]) {
    if (!has_program_name(argc, argv)) {
        return 1;
    }
    if (handle_info_flags(argc, argv, print_help)) {
        return 0;
    }
    init_cpptrace(argv[0]);
    // Before any of the lookups below, so an argument this binary does not have
    // stops the run rather than being read past.
    const std::optional<std::string> unknown = find_unknown_arg(
        argc, argv,
        {"--input", "--output-dir", "--config", "--format", "--seed",
         "--write-config-reference", "--check-config-reference"},
        {"--cpu-report", "--diagnostics", "--repair-summary", "--version", "-h",
         "--help"});
    if (unknown.has_value()) {
        std::cerr << "Unknown argument: '" << *unknown << "'\n"
                  << "Try '" << argv[0] << " --help' for the accepted flags. "
                  << "Search parameters such as generations and population size"
                  << " are config keys, set with --config <file>.\n";
        return 1;
    }
    // Hidden: the config-reference build target and its ctest entry.
    for (const bool check : {false, true}) {
        const std::optional<std::string> root = parse_string_arg(
            argc, argv,
            check ? "--check-config-reference" : "--write-config-reference");
        if (root.has_value()) {
            return config_reference(*root, check);
        }
    }
    Config cfg;
    const std::optional<std::string> config_path =
        parse_string_arg(argc, argv, "--config");
    if (config_path.has_value()) {
        try {
            cfg = config_from_toml(*config_path);
        } catch (const std::exception& exc) {
            std::cerr << exc.what() << "\n";
            return 1;
        }
    }
    cfg.report.cpu_timing = has_flag(argc, argv, "--cpu-report");
    cfg.report.diagnostics = has_flag(argc, argv, "--diagnostics");
    cfg.report.repair_summary = has_flag(argc, argv, "--repair-summary");
    start_solvers(cfg.runtime);

    const std::optional<std::string> input_path =
        parse_string_arg(argc, argv, "--input");
    const std::optional<std::string> output_dir =
        parse_string_arg(argc, argv, "--output-dir");
    if (!input_path.has_value() || !output_dir.has_value()) {
        std::cerr << "Usage: " << argv[0]
                  << " --input <spec.json> --output-dir <dir> [--seed <n>]\n"
                  << "Try '" << argv[0] << " --help' for more information.\n";
        return 1;
    }
    if (!std::filesystem::is_directory(*output_dir)) {
        std::cerr << "Output directory does not exist: " << *output_dir << "\n";
        return 1;
    }
    const std::optional<std::string> format_arg =
        parse_string_arg(argc, argv, "--format");
    const std::optional<RepairInput> format =
        resolve_input_format(format_arg, *input_path);
    if (!format.has_value()) {
        // resolve_input_format only declines when --format was given, so the
        // fallback here is unreachable; it is what lets the access be checked.
        std::cerr << "Unknown --format value: '" << format_arg.value_or("")
                  << "' (expected 'fretish', 'tlsf' or 'psp')\n";
        return 1;
    }
    const std::optional<std::string> seed_arg =
        parse_string_arg(argc, argv, "--seed");
    std::optional<std::size_t> seed;
    if (seed_arg.has_value()) {
        seed = parse_seed(*seed_arg);
        if (!seed.has_value()) {
            std::cerr << "Invalid --seed value: '" << *seed_arg
                      << "' (expected a non-negative integer)\n";
            return 1;
        }
    }
    int status = 0;
    switch (*format) {
        case RepairInput::Tlsf:
            status = run_tlsf_repair(cfg, *input_path, *output_dir, seed);
            break;
        case RepairInput::Psp:
            status = run_psp_repair(cfg, *input_path, *output_dir, seed);
            break;
        case RepairInput::Fretish:
            status = run_fretish_repair(cfg, *input_path, *output_dir, seed);
            break;
    }
    // A run that stopped early, on an error, has not claimed run.json; this
    // keeps the SIGTERM watchdog from writing one while the process exits.
    termination::finish();
    return status;
}
