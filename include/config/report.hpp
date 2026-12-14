#pragma once

/// @file
/// What `peredur` prints at exit. Set by command-line flags alone, so none of
/// it is a TOML key.

/// Exit reports chosen on the command line.
struct ReportOptions {
    /// Print the CPU-attribution report (own code against the external tools,
    /// via getrusage and per-tool wait4). Set by `peredur --cpu-report` alone:
    /// it asks about one interactive run rather than about the search, so it is
    /// not a TOML key.
    bool cpu_timing = false;
    /// Print the filter report and the engine-internal counters at exit. Set
    /// by `peredur --diagnostics` alone, like cpu_timing. Every figure
    /// is also written to `<output-dir>/run.json` on every successful run.
    bool diagnostics = false;
    /// Follow the closing count with what each written repair changed: the
    /// formulae it dropped and the ones it put in their place. Set by
    /// `peredur --repair-summary` alone, like cpu_timing.
    bool repair_summary = false;
};
