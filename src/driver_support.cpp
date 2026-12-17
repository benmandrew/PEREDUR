#include "driver_support.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "runner/black.hpp"
#include "thread_pool.hpp"
#include "tlsf/document.hpp"
#include "tlsf/specification.hpp"
#include "version.hpp"

bool has_program_name(int argc, const char* const* argv) {
    if (argc == 0 || argv == nullptr || argv[0] == nullptr) {
        std::cerr << "fatal: missing argv[0]\n";
        return false;
    }
    return true;
}

bool has_flag(int argc, const char* const* argv, const char* flag) {
    for (int i = 1; i < argc; ++i) {
        if (argv[i] != nullptr && std::string(argv[i]) == flag) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> parse_string_arg(int argc, const char* const* argv,
                                            const char* flag) {
    for (int i = 1; i < argc - 1; ++i) {
        if (argv[i] != nullptr && std::string(argv[i]) == flag) {
            if (argv[i + 1] != nullptr) {
                return std::string(argv[i + 1]);
            }
        }
    }
    return std::nullopt;
}

bool handle_info_flags(int argc, const char* const* argv,
                       void (*print_usage)(const char*)) {
    if (has_flag(argc, argv, "--version")) {
        version::print(std::cout);
        return true;
    }
    if (has_flag(argc, argv, "-h") || has_flag(argc, argv, "--help")) {
        print_usage(argv[0]);
        return true;
    }
    return false;
}

std::vector<std::string> collect_argument_paths(int argc,
                                                const char* const* argv) {
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        if (argv[i] != nullptr) {
            paths.emplace_back(argv[i]);
        }
    }
    return paths;
}

std::optional<std::string> read_file_contents(const std::string& path) {
    const std::ifstream file(path);
    if (!file) {
        return std::nullopt;
    }
    std::ostringstream contents;
    contents << file.rdbuf();
    return contents.str();
}

std::string read_file_or_throw(const std::string& path, const char* failure,
                               bool name_path) {
    std::optional<std::string> contents = read_file_contents(path);
    if (!contents.has_value()) {
        throw std::runtime_error(name_path ? std::string(failure) + ": " + path
                                           : std::string(failure));
    }
    return std::move(*contents);
}

std::optional<tlsf::Specification> load_tlsf_or_report(
    const std::string& path) {
    const std::optional<std::string> contents = read_file_contents(path);
    if (!contents.has_value()) {
        std::cerr << path << ": cannot read file\n";
        return std::nullopt;
    }
    try {
        return tlsf::parse_document(*contents, path);
    } catch (const std::exception& exc) {
        std::cerr << path << ": " << exc.what() << "\n";
        return std::nullopt;
    }
}

std::optional<std::string> find_unknown_arg(
    int argc, const char* const* argv,
    const std::vector<std::string>& value_flags,
    const std::vector<std::string>& bare_flags) {
    auto contains = [](const std::vector<std::string>& flags,
                       const std::string& arg) {
        return std::find(flags.begin(), flags.end(), arg) != flags.end();
    };
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        std::string arg(argv[i]);
        if (contains(value_flags, arg)) {
            // Skip the value, so a path or a seed that happens to look like a
            // flag is not itself reported as unknown.
            ++i;
            continue;
        }
        if (contains(bare_flags, arg)) {
            continue;
        }
        return arg;
    }
    return std::nullopt;
}

void start_solvers(const RuntimeConfig& cfg) {
    apply_tool_timeouts(cfg);
    if (cfg.parallel > 0) {
        set_thread_pool_size(cfg.parallel);
    }
}

Config offline_config(const OfflineSolvers& solvers) {
    Config cfg;
    cfg.runtime.black_timeout = solvers.black_timeout;
    cfg.runtime.ltlsynt_timeout = solvers.ltlsynt_timeout;
    if (solvers.ltlsynt_timeout.count() == 0) {
        cfg.runtime.ltlsynt_decompose_budget = std::chrono::milliseconds{0};
    }
    cfg.runtime.ltl2tgba_timeout = std::chrono::milliseconds{60'000};
    // ltlfilt's default is 10 s, and config.hpp justifies it by "an abandoned
    // call costs only a missed simplification, never an individual". That
    // premise fails here. It bounds the `--remove-wm` rewrite
    // check_satisfiability runs before black, whose fold to "0" or "1" is the
    // verdict: losing it hands the query to a solver black.cpp records as
    // unsound on W under negation, and the driver prints whatever comes back
    // as the relation. Sized at 300 s off amba, whose spec-against-ideal
    // queries needed up to 145 s under the `--simplify` pass this path once
    // ran. A pair can cost minutes, which is affordable offline and would not
    // be inside a run.
    cfg.runtime.ltlfilt_timeout = std::chrono::milliseconds{300'000};
    cfg.runtime.spot_server = solvers.spot_server;
    cfg.runtime.black_server = solvers.black_server;
    cfg.runtime.controller_reuse_min_guarantees =
        solvers.controller_reuse_min_guarantees;
    cfg.runtime.parallel = solvers.parallel;
    return cfg;
}

std::optional<bool> read_solver_flag(int argc, const char* const* argv,
                                     int& idx, OfflineSolvers& solvers,
                                     SolverFlags flags) {
    const std::string flag(argv[idx]);
    if (flag == "--no-spot-server") {
        solvers.spot_server = false;
        return true;
    }
    if (flag == "--no-black-server") {
        solvers.black_server = false;
        return true;
    }
    const bool is_timeout = flag == "--timeout";
    if (!is_timeout && !(flags.jobs && flag == "--jobs")) {
        return std::nullopt;
    }
    const bool zero_allowed =
        is_timeout && flags.timeout == SolverFlags::Timeout::Ltlsynt;
    if (idx + 1 >= argc || argv[idx + 1] == nullptr) {
        std::cerr << flag << " expects a value\n";
        return false;
    }
    const std::optional<std::size_t> value = parse_seed(argv[++idx]);
    if (!value.has_value() || (*value == 0 && !zero_allowed)) {
        std::cerr << flag << " expects a "
                  << (zero_allowed ? "whole number" : "positive integer")
                  << "\n";
        return false;
    }
    if (!is_timeout) {
        solvers.parallel = *value;
    } else if (flags.timeout == SolverFlags::Timeout::Ltlsynt) {
        solvers.ltlsynt_timeout = std::chrono::seconds{*value};
    } else {
        solvers.black_timeout = std::chrono::seconds{*value};
    }
    return true;
}

std::string solver_flags_usage(SolverFlags flags) {
    std::string text =
        flags.timeout == SolverFlags::Timeout::Ltlsynt
            ? "  --timeout S  ltlsynt's budget per query in seconds (default\n"
              "               60). 0 is no limit and one attempt; otherwise a\n"
              "               decomposed attempt past 1 s is asked again\n"
              "               without decomposition.\n"
            : "  --timeout S  Per-black-call budget in seconds (default: "
              "20).\n";
    if (flags.jobs) {
        text +=
            "  --jobs N     Solver calls in flight (default: hardware "
            "concurrency).\n";
    }
    return text +
           "  --no-spot-server  Exec each Spot call instead of forking it\n"
           "               from the fork server (runtime.spot_server).\n"
           "  --no-black-server  Exec each black call instead of asking\n"
           "               the black server (runtime.black_server).\n";
}

SatisfiabilityChecker& start_offline_solvers(const OfflineSolvers& solvers) {
    start_solvers(offline_config(solvers).runtime);
    SatisfiabilityChecker& checker = global_sat_checker();
    if (solvers.whole_spec_queries) {
        // Measured over maximal's own queries, whole-spec implications of
        // 1000-1600 characters: an unsimplified query runs about 2x longer
        // than a simplified one, so the 500ms SPOT budget tuned for the search
        // tips over under load and an undecided `ExpectUnsat` query keeps both
        // sides. Giving SPOT black's budget instead restored agreement on 264
        // of 264 cut-values across a 10-run sample. The FRETISH path takes the
        // same setting, which is what its own final filters run under
        // (src/repair/evolution.cpp).
        checker.set_spot_budget(solvers.black_timeout);
    }
    return checker;
}

std::optional<std::size_t> parse_seed(const std::string& text) {
    // Checked before std::stoull rather than after, because stoull is happy to
    // stop at the first non-digit and to wrap a leading '-' round to the top of
    // the range; neither reports anything the caller could notice.
    const bool all_digits =
        !text.empty() &&
        std::all_of(text.begin(), text.end(), [](unsigned char character) {
            return std::isdigit(character) != 0;
        });
    if (!all_digits) {
        return std::nullopt;
    }
    try {
        const auto value = std::stoull(text);
        if constexpr (sizeof(value) > sizeof(std::size_t)) {
            if (value > std::numeric_limits<std::size_t>::max()) {
                return std::nullopt;
            }
        }
        return static_cast<std::size_t>(value);
    } catch (const std::out_of_range&) {
        return std::nullopt;
    }
}
