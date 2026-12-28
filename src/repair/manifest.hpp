#pragma once

/// @file manifest.hpp
/// @brief Writes the per-run provenance record beside a run's repairs.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "genetic/pipeline.hpp"

struct Config;

struct ConfigKey;

/// The manifest's filename within a run's output directory. Exposed because
/// that directory is also the one `compare --repairs` is pointed at, so every
/// reader walking it for repairs has to know which entry is not one.
inline constexpr const char* k_run_manifest_name = "run.json";

/// The record scripts/run_experiments.py writes beside the manifest, saying
/// how the harness saw the run end. Like the manifest, it is JSON and not a
/// repair.
inline constexpr const char* k_harness_record_name = "harness.json";

/// Whether `name` is one of a run directory's own records rather than a
/// repair: every reader walking that directory for FRETISH repairs skips these.
inline bool is_run_record(const std::string& name) {
    return name == k_run_manifest_name || name == k_harness_record_name;
}

/// The effective config as `run.json` records it, one field per
/// `k_config_keys` entry, nested as the TOML sections are.
nlohmann::json config_json(const Config& cfg);

/// Where `entry` sits in config_json(), as a JSON pointer.
nlohmann::json::json_pointer config_pointer(const ConfigKey& entry);

/// Which repair path a run took, for the config keys it does not read.
enum class RepairInput : std::uint8_t { Fretish, Tlsf, Psp };

/// Dotted paths of the config keys that @p input never reads and that @p cfg
/// sets to something other than the built-in default, in a fixed order.
///
/// The key set is one shared schema, so a config meant for one path is
/// accepted by the other. Campaign configs and example-config.toml set every
/// key, so a key the path ignores is only worth mentioning when its value
/// differs from the default: that is a config that asks for something the run
/// will not do.
std::vector<std::string> ignored_non_default_keys(const Config& cfg,
                                                  RepairInput input);

/// The paths that read the key at dotted path @p key, as the warning about an
/// ignored key names them: "FRETISH", "TLSF", "PSP" or "FRETISH and PSP".
/// Empty for a key both FRETISH and TLSF read or one no row names.
std::string key_reader_name(const std::string& key);

/// Writes `<output_dir>/run.json`: what produced this directory.
///
/// An output directory used to name its own inputs nowhere. The seed went to
/// stdout, the effective configuration went nowhere at all, and the commit was
/// only ever available by asking the binary that had already exited. A reader
/// holding the directory alone -- an artefact reviewer, or the same user a
/// month later -- could not tell which of the run's settings produced it.
/// scripts/run_experiments.py already writes a manifest per campaign; this is
/// the same record for a single run.
///
/// Includes the per-tool call and timeout counts because the tool budgets
/// default on: a wall-clock budget makes output depend on the machine, so two
/// runs of one seed can differ legitimately, and the timeout counts are what
/// separates that from a real difference.
///
/// Records each external tool's resolved path, whether an environment
/// override supplied it, and its version line, in `external_tools`. Each tool
/// is run once for its version here; one that cannot be run records a null
/// version and the reason, and the manifest is still written.
///
/// Reports how the run ended, from @p budget: `stopped_by`, `generations_run`
/// and `individuals_bred`. A survival analysis needs to tell a run that spent
/// its whole budget from one that finished early, and the wall time alone
/// cannot -- a run that stops on its deadline and one killed by the harness
/// look the same from outside, except that the killed one writes no manifest at
/// all.
///
/// The config block records every key the path @p input never reads as null,
/// whatever it was set to, so an archived run does not claim a setting its
/// search could not have used.
///
/// The manifest is written under a temporary name and renamed into place, so
/// a reader never sees half of one.
///
/// Best-effort. A directory that cannot be written warns on stderr and the run
/// still reports its repairs, which are the thing the user asked for.
void write_run_manifest(const std::string& output_dir,
                        const std::string& input_path, std::size_t seed,
                        const Config& cfg, const SearchBudget& budget,
                        RepairInput input);

/// How a run ended, as its manifest reports it.
enum class RunEnd : std::uint8_t {
    /// The search and its output tail completed.
    Finished,
    /// SIGTERM stopped the run (src/repair/termination.hpp).
    Killed,
};

/// Writes the stats-only `run.json` of a run SIGTERM stopped: `stopped_by`
/// reads `killed`, and every counter is as the run's threads last left it,
/// read while they may still be running, so a count can be slightly stale.
///
/// What the end of the search would have written is null: `n_repairs`,
/// `n_accumulated_repairs`, `final_front`, `finish_wall_s`,
/// `finish_wait_pre_climb_s` and `finish_wait_post_climb_s`. So are
/// `input_screen` and `input_screen_error`, which are strings the screen may
/// still be writing. @p budget is null for a run stopped before its search
/// began; `wall_s` is then null, `generations_run` 0 and `individuals_bred`
/// null.
void write_killed_manifest(const std::string& output_dir,
                           const std::string& input_path, std::size_t seed,
                           const Config& cfg, const SearchBudget* budget,
                           RepairInput input);
