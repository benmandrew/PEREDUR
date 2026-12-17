#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "config/runtime.hpp"
#include "runner/black.hpp"
#include "tlsf/specification.hpp"

struct Config;

// Argument handling shared by the CLI drivers (peredur, compare, realize, ltl
// and mucs). Each driver still owns its own usage text and its own flags; only
// the pieces every one of them needs identically live here.

// False, after saying so on stderr, when the driver was started without an
// argv[0]: every usage message names the program by it.
bool has_program_name(int argc, const char* const* argv);

bool has_flag(int argc, const char* const* argv, const char* flag);

std::optional<std::string> parse_string_arg(int argc, const char* const* argv,
                                            const char* flag);

// Answers --version and -h/--help, reporting usage through @p print_usage so
// each driver keeps its own text and output stream. True when one of them
// fired and the caller should exit successfully.
//
// Both flags report on the binary rather than on a run, so they are answered
// before anything else: interrogating a binary must not require valid
// arguments, and --version in particular is what a harness calls to find out
// what it is about to run.
bool handle_info_flags(int argc, const char* const* argv,
                       void (*print_usage)(const char*));

std::vector<std::string> collect_argument_paths(int argc,
                                                const char* const* argv);

// Nullopt when the file cannot be opened. Each driver words that failure its
// own way -- one throws, the others print and return -- so it is reported here
// as absence rather than decided.
std::optional<std::string> read_file_contents(const std::string& path);

// The contents of @p path, for the drivers that report an unreadable file by
// throwing into a handler they already have. The std::runtime_error carries
// @p failure, followed by ": " and the path when @p name_path is set.
std::string read_file_or_throw(const std::string& path, const char* failure,
                               bool name_path = true);

// Reads and parses the basic-TLSF file at @p path, or prints
// "<path>: <reason>" to stderr and returns nullopt when it cannot be read or
// does not parse.
std::optional<tlsf::Specification> load_tlsf_or_report(const std::string& path);

// The one place a driver's solver settings are applied: the tool budgets,
// the decomposition re-ask, the Spot server, the realizability backend, the
// controller store and the thread pool. Every driver calls this or
// start_offline_solvers once, before its first query, and nothing else applies
// any of them: scripts/check_solver_entry.py fails the lint target otherwise.
// Drivers that set these one at a time drifted apart, and realize and mucs ran
// ltlsynt with no limit and no re-ask until 2026-12-05.
void start_solvers(const RuntimeConfig& cfg);

// Solver settings for a driver that reads no config. These drivers query
// specifications a search or a person has already stretched, and run rarely,
// so every budget is generous next to a run's.
struct OfflineSolvers {
    // black's budget, and SPOT's first look on an implication when
    // whole_spec_queries is set.
    std::chrono::milliseconds black_timeout{20'000};
    // Gives SPOT black_timeout in place of the search's 500 ms, for drivers
    // that ask whole-specification implications.
    bool whole_spec_queries = false;
    // 0 is no limit. It also makes one ltlsynt attempt with no decomposition
    // re-ask, since a re-ask with no limit could run where the decomposed
    // attempt would have finished; that is realize's behaviour before
    // 2026-12-05.
    std::chrono::milliseconds ltlsynt_timeout{60'000};
    bool spot_server = RuntimeConfig{}.spot_server;
    bool black_server = RuntimeConfig{}.black_server;
    // 0 turns the controller store off. It pays only across many queries on
    // one family, so a driver asking one query turns it off.
    std::size_t controller_reuse_min_guarantees =
        RuntimeConfig{}.controller_reuse_min_guarantees;
    // Worker threads; 0 keeps the pool sized by the CPU affinity.
    std::size_t parallel = 0;
};

// Which budget a driver's `--timeout` sets, and whether it takes `--jobs`.
struct SolverFlags {
    enum class Timeout : std::uint8_t {
        // black's, and SPOT's on a whole-specification implication; a
        // positive number of seconds.
        Black,
        // ltlsynt's; 0 is OfflineSolvers::ltlsynt_timeout's no limit.
        Ltlsynt,
    };
    Timeout timeout = Timeout::Black;
    bool jobs = false;
};

// Reads the solver flag at `argv[idx]` into @p solvers: `--no-spot-server`,
// `--no-black-server`, `--timeout S` and, where @p flags allows it, `--jobs N`.
// Nullopt when `argv[idx]` is none of them. Otherwise moves `idx` past any
// value and returns whether it read one, having printed the error when it did
// not.
std::optional<bool> read_solver_flag(int argc, const char* const* argv,
                                     int& idx, OfflineSolvers& solvers,
                                     SolverFlags flags);

// The usage lines for the flags read_solver_flag reads under @p flags.
std::string solver_flags_usage(SolverFlags flags);

// The Config start_offline_solvers applies for @p solvers.
Config offline_config(const OfflineSolvers& solvers);

// start_solvers over offline_config(@p solvers), then SPOT's budget; returns
// the satisfiability checker every query shares.
SatisfiabilityChecker& start_offline_solvers(const OfflineSolvers& solvers);

// Nullopt when @p text is not a complete run of decimal digits naming a value
// that fits. Only a whole-string match is accepted, so "12abc" and "-1" are
// rejected rather than silently read as 12 and as a wrapped 2^64-1: a seed is
// what makes a run reproducible, and a typo that still starts a run pins the
// result to a value nobody chose.
std::optional<std::size_t> parse_seed(const std::string& text);

// The first argument that is neither a flag the driver knows nor the value
// belonging to one, or nullopt when every argument is accounted for.
// @p value_flags take the following argument as their value; @p bare_flags
// stand alone.
//
// Callers used to look up only the flags they recognised and ignore the rest,
// so a plausible-looking flag the binary does not have ran a whole search
// against the defaults without a word. The ones that catch people name real
// config keys, generations and population size among them, which is exactly
// why they look like they should work. Silently running something other than
// what was asked for is worse than refusing to start.
std::optional<std::string> find_unknown_arg(
    int argc, const char* const* argv,
    const std::vector<std::string>& value_flags,
    const std::vector<std::string>& bare_flags);
