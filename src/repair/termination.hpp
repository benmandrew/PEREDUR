#pragma once

/// @file termination.hpp
/// @brief SIGTERM handling for `peredur`: a stats-only `run.json`, then exit.
///
/// A harness enforcing a wall-clock cap (`scripts/run_experiments.py`) sends
/// SIGTERM at the cap and SIGKILL after a grace period. Without this, the run
/// left no manifest, and every counter it had gathered was lost with it. With
/// it, SIGTERM wakes a watchdog thread, which writes a `run.json` whose
/// `stopped_by` reads `killed` (write_killed_manifest) and exits the process
/// with k_killed_exit_status.
///
/// The signal handler only writes one byte to a pipe; everything else happens
/// on the watchdog thread. The search's threads keep running while it reads
/// their counters, so a count can be slightly stale. The watchdog reads only
/// plain counters and blocks guarded by their own locks, never anything the
/// end of the search builds (see write_killed_manifest).
///
/// The run's tool children die with the process, as they do under SIGKILL: a
/// child of an exec has PR_SET_PDEATHSIG set (the reaper on macOS), and a tool
/// server exits on end of file on its stdin.
///
/// A run and the watchdog race for `run.json` through one atomic state. The
/// run claims it with finish() before it writes its own manifest; once it has,
/// SIGTERM does nothing and the run ends as it would have. Once the watchdog
/// has claimed it, finish() blocks until the watchdog ends the process, so
/// that nothing the watchdog reads is destroyed under it.

#include <cstddef>
#include <string>

#include "manifest.hpp"

struct Config;

namespace termination {

/// The exit status of a run SIGTERM stopped once its `run.json` is written:
/// 128 + SIGTERM, the status a shell reports for a process the signal killed.
inline constexpr int k_killed_exit_status = 143;

/// Installs the SIGTERM handler and starts the watchdog thread, copying what
/// the manifest names. Called once per process, before the run reads its
/// input. Until begin_search, a killed run's manifest has no search budget.
void watch(const Config& cfg, const std::string& input_path,
           const std::string& output_dir, std::size_t seed, RepairInput input);

/// Claims `run.json` for a run that is about to write its own. Returns at
/// once if SIGTERM has not claimed it first (and on every later call);
/// otherwise blocks until the watchdog exits the process.
void finish();

/// Hands @p budget to the watchdog for the lifetime of this object, which
/// must not outlive the budget. Its destructor calls finish(), so the
/// watchdog never reads a budget that has gone.
class SearchScope {
   public:
    explicit SearchScope(const SearchBudget& budget);
    ~SearchScope();
    SearchScope(const SearchScope&) = delete;
    SearchScope& operator=(const SearchScope&) = delete;
    SearchScope(SearchScope&&) = delete;
    SearchScope& operator=(SearchScope&&) = delete;
};

}  // namespace termination
