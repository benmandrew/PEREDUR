#pragma once

/// @file
/// The `[runtime]` section: tool budgets, parallelism and the realizability
/// backend.

#include <chrono>
#include <cstddef>

#include "config/enums.hpp"
#include "thread_pool.hpp"

/// Tool budgets and parallelism (`[runtime]`).
struct RuntimeConfig {
    std::chrono::milliseconds black_timeout{1000};
    /// Per-call wall-clock budget for ltlsynt realizability checks; 0 disables
    /// it. ltlsynt has no internal timeout, and the search occasionally builds
    /// queries that run for minutes. A call over budget is killed and reported
    /// as undecided: no repair is admitted on it, and the well-separation check
    /// rejects the candidate. An undecided verdict is memoised like any other
    /// (see RealizabilityChecker), so a formula abandoned once stays undecided
    /// for the rest of the run.
    std::chrono::milliseconds ltlsynt_timeout{10'000};
    /// How long a query's first ltlsynt attempt, with SPOT's default
    /// decomposition, may run before it is killed and the query is asked again
    /// with `--decompose=no` in what is left of ltlsynt_timeout; 0, or a value
    /// at or above that timeout, asks once for the whole budget. Neither
    /// setting wins alone: on SPOT 2.16.1, lift's slow queries finish without
    /// decomposition in a fraction of the time, while 21 of liquid-mixer's
    /// 5 ms queries time out.
    std::chrono::milliseconds ltlsynt_decompose_budget{1'000};
    /// Per-call wall-clock budget for the ltl2tgba model-counting exec; 0
    /// disables it. The deterministic (-D) construction can blow up
    /// super-exponentially on deeply nested formulae (multi-GB, minutes to
    /// hours). A call over budget is killed and the requirement pair it was
    /// counting scores 0, as unknown, leaving the individual in the run. Looser
    /// than the ltlsynt budget because a legitimate determinisation can take
    /// tens of seconds.
    std::chrono::milliseconds ltl2tgba_timeout{60'000};
    /// Which engine counts a formula's length-k traces for semantic
    /// similarity; see TraceCounter. Each engine is held to ltl2tgba_timeout.
    TraceCounter trace_counter = TraceCounter::Dfa;
    /// Per-call wall-clock budget for each ltlfilt exec. Its passes can blow up
    /// on the deep nested-X conjunctions the search builds, and an abandoned
    /// call costs one undecided query, never an individual.
    std::chrono::milliseconds ltlfilt_timeout{10'000};
    /// Scoring thread pool size. The default is available_parallelism(), which
    /// is the hardware concurrency narrowed by the CPU affinity mask and the
    /// cgroup CPU quota where those apply -- so a containerised run is sized by
    /// what the container was given rather than by what the host has.
    std::size_t parallel = available_parallelism();
    /// How many steps past its current one the MRS walk queries ahead, under
    /// both outcomes of each step it has not yet settled, on pool workers that
    /// would otherwise sit idle (see status_score_mrs). 0 turns it off. The
    /// walk still asks every query it asked before, in the same order, so the
    /// score is unchanged; what moves is wall time, and the ltlsynt execs
    /// spent on the branches the walk does not take.
    ///
    /// Depth d keeps up to 2^(d+1) - 2 queries in flight beside the walk's
    /// own, and lets the walk settle up to d + 1 steps per query time where it
    /// settled one. Each deeper level doubles the queries for one more step,
    /// and only one query per level is ever used. Values above 8 read as 8.
    std::size_t mrs_speculation_depth = 2;
    /// The fewest guarantees a FRETISH realizability query needs before the
    /// stored controllers are tried on it ahead of ltlsynt; 0 turns the store
    /// off. Only a controller's pass is believed, so the store never makes a
    /// verdict wrong; it changes a verdict only where ltlsynt's own was wrong,
    /// as SPOT 2.15.1's decomposition was on some queries.
    std::size_t controller_reuse_min_guarantees = 10;
    /// How long, in milliseconds, the input specification's own realizability
    /// query must take at the startup budget screen for the stored controllers
    /// to be tried; 0 tries them whatever it took. A try costs about 20 ms of
    /// controller checks and saves an exec on 30-70% of tries, so it pays only
    /// where execs are slow. The screen took 8-10 ms on liquid-mixer,
    /// valu3s-uc6 and fsm-lmcps, where the store cost a quarter of the wall
    /// time, and 441-452 ms on lift, where it halved it.
    std::chrono::milliseconds controller_reuse_min_screen{40};
    /// How long a lookahead query may keep running once the walk has settled
    /// its branch the other way, before its exec is killed; 0 kills at once.
    /// A query that finishes inside the grace still fills the caches for later
    /// candidates, while one heading for the ltlsynt timeout stops costing
    /// CPU. The walk kills whatever is still running when it returns,
    /// whatever the grace, since it waits for those tasks.
    std::chrono::milliseconds mrs_lookahead_kill_grace{2'000};
    /// Run ltlsynt, ltlfilt, ltl2tgba and autfilt through spot-forkserver, one
    /// forked child of the tool's own code per call, in place of an exec
    /// each. Same answers, without the 4-5 ms of start-up a call; see "Tool
    /// subprocesses" in docs/dev/performance.md. On by default since
    /// 2026-12-05; off reproduces an earlier archive, since a faster call
    /// decides some timeout-bounded queries an exec would not.
    bool spot_server = true;
    /// Whether the config file set runtime.spot_server itself. Not a key:
    /// where the server cannot run, only an explicit request warns, and the
    /// default falls back to execs quietly.
    bool spot_server_explicit = false;
    /// Answer black's satisfiability and model queries through black-server,
    /// one long-lived process per concurrent caller that runs black's own
    /// solver, in place of an exec each. Same answers, without the 10-11 ms
    /// of start-up a call; see "black server" in docs/dev/performance.md.
    bool black_server = true;
    /// Whether the config file set runtime.black_server itself, as for
    /// spot_server_explicit.
    bool black_server_explicit = false;
    /// Which engine decides realizability queries; see RealizabilityBackend
    /// and "Symbolic realizability backend" in docs/dev/performance.md.
    RealizabilityBackend realizability_backend = RealizabilityBackend::Escalate;
    /// Per-call wall-clock budget for the symbolic backend; 0 disables it. A
    /// query that overruns it goes to ltlsynt with ltlsynt's own budget.
    std::chrono::milliseconds symbolic_timeout{10'000};
    /// Escalate backend only: how long ltlsynt's first attempt runs before the
    /// query is put to the symbolic game. 0 turns escalation off.
    std::chrono::milliseconds symbolic_escalate_after{250};
    /// Escalate backend only: the symbolic game's budget on an escalated
    /// query, after which ltlsynt resumes.
    std::chrono::milliseconds symbolic_escalate_budget{2'000};
    /// Per-call wall-clock budget for tools/breach; 0 disables it. A query that
    /// overruns it leaves its candidate last among those it is tied with. Read
    /// only under fitness.status_tiebreak = "breach".
    std::chrono::milliseconds breach_timeout{2'000};
    /// A fitness function that throws (in practice an external tool failing on
    /// one evolved formula) costs that individual rather than the whole run,
    /// and so does a per-generation filter check that throws (see
    /// make_predicate_filter), each stage held to this fraction separately.
    /// Above this fraction of a generation the tooling is broken rather than
    /// the formula, and the run aborts. A single failure is always tolerated,
    /// whatever the population size. 0.15 dates from when an ltl2tgba timeout
    /// dropped its individual, and enough landed in one generation on the heavy
    /// TLSF specifications to trip a 5% bound; a timeout now scores the pair
    /// as unknown (see ltl2tgba_timeout).
    double max_scoring_failure_rate = 0.15;
};

/// Applies every per-tool timeout in `cfg` to the process-global runner
/// singletons. Drivers call this rather than setting the tools they remember,
/// so none runs unbounded whatever the config says.
void apply_tool_timeouts(const RuntimeConfig& cfg);
