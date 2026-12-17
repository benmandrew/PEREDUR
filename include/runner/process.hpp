#pragma once

/// @file process.hpp
/// @brief The fork/exec wrapper behind every external tool runner (ltl2tgba,
///        ltlsynt, black, ltlfilt, ganak, node), holding the timeout and
///        orphan-containment policy in one place.

#include <sys/types.h>  // NOLINT(build/include_order) — pid_t

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/// Outcome of one external tool invocation.
struct ProcessResult {
    /// The child's exit status, or 128 + signal number if a signal killed it
    /// (including the SIGKILL this wrapper sends on timeout).
    int m_exit_code = -1;
    /// Merged stdout and stderr, as far as it was read before EOF or timeout.
    std::string m_output;
    /// The child's user+sys CPU seconds, from wait4's rusage.
    double m_cpu_s = 0.0;
    /// Wall seconds from the start of the call to the reap.
    double m_wall_s = 0.0;
    /// True if the deadline expired: the output is partial and the process
    /// group was killed.
    bool m_timed_out = false;
    /// True if the output passed the cap of execute_and_capture_capped: the
    /// output is partial and the process group was killed. Never set by the
    /// other entry points, which have no cap.
    bool m_output_capped = false;
};

/// Raised by execute_and_capture and execute_and_capture_with_input when the
/// calling thread's ExecCancelScope flag is set, after the child is killed and
/// reaped, or before any child is started.
///
/// Deliberately not a std::exception. The runners and filters turn a
/// std::exception from a tool into an undecided answer, and some memoise it.
/// A cancelled exec answers nothing, so it must pass every such handler and
/// reach the code that installed the scope, leaving no cache entry behind.
struct ExecCancelled {};

/// Installs `flag` as the calling thread's cancellation signal for as long as
/// the scope lives, restoring the previous one on exit. While the flag is set,
/// every exec on this thread kills its process group, as a timeout does, and
/// raises ExecCancelled. With no scope installed, an exec polls nothing and
/// behaves as before.
///
/// `after_grace`, when given, is a softer signal: while it is set, an exec is
/// killed only once it has run for `grace`, so one that was nearly done still
/// returns its answer.
class ExecCancelScope {
   public:
    /// The signals an exec on this thread polls.
    struct Signal {
        const std::atomic<bool>* m_now = nullptr;
        const std::atomic<bool>* m_after_grace = nullptr;
        std::int64_t m_grace_ms = 0;
        /// The RunCancelScope flag in force, which a nested ExecCancelScope
        /// keeps: cancelling the run cancels every exec under it.
        const std::atomic<bool>* m_run = nullptr;
    };

    explicit ExecCancelScope(
        const std::atomic<bool>& flag,
        const std::atomic<bool>* after_grace = nullptr,
        std::chrono::milliseconds grace = std::chrono::milliseconds{0});
    ~ExecCancelScope();
    ExecCancelScope(const ExecCancelScope&) = delete;
    ExecCancelScope& operator=(const ExecCancelScope&) = delete;
    ExecCancelScope(ExecCancelScope&&) = delete;
    ExecCancelScope& operator=(ExecCancelScope&&) = delete;

   private:
    Signal m_previous;
};

/// Installs `flag` as the calling thread's run cancellation for as long as the
/// scope lives, restoring the previous one on exit. While the flag is set,
/// every exec on this thread is cancelled as under ExecCancelScope, raising
/// ExecCancelled, and an ExecCancelScope opened inside this scope keeps the
/// flag beside its own.
///
/// Unlike ExecCancelScope, the flag follows work handed to the thread pool:
/// run_bounded_async gives each task it launches the flag of the thread that
/// launched it (see current()), so a whole parallel region is cancelled with
/// the thread that waits on it. A null `flag` installs nothing, so a task
/// launched outside any scope runs as before.
class RunCancelScope {
   public:
    explicit RunCancelScope(const std::atomic<bool>* flag);
    ~RunCancelScope();
    RunCancelScope(const RunCancelScope&) = delete;
    RunCancelScope& operator=(const RunCancelScope&) = delete;
    RunCancelScope(RunCancelScope&&) = delete;
    RunCancelScope& operator=(RunCancelScope&&) = delete;

    /// The calling thread's run cancellation flag, or null with none.
    [[nodiscard]] static const std::atomic<bool>* current();

   private:
    const std::atomic<bool>* m_previous;
};

/// Raises ExecCancelled when the calling thread's run cancellation flag
/// (RunCancelScope) is set, and does nothing otherwise. In-process work that
/// can run for minutes calls it between steps, so the run's cancellation is not
/// held up by work that is not an exec. It reads only the run flag, never an
/// ExecCancelScope's own, so work under a scope that is not the run's goes on
/// as before.
void throw_if_run_cancelled();

/// How to resolve arguments[0] to a binary.
enum class ExecutableLookup : std::uint8_t {
    /// execv, for the full paths CMake resolves for the tools it fetches or
    /// builds (ltl2tgba, ltlsynt, ltlfilt, black, ganak).
    AbsolutePath,
    /// execvp, for a general system interpreter found on PATH (node).
    SearchPath,
};

/// Runs `arguments` with stdout and stderr merged into the returned output,
/// reaping the child before returning.
///
/// A non-zero `timeout` is a wall-clock budget over the whole call, covering
/// both waiting for output and reaping. On expiry the child's process group is
/// SIGKILLed and `m_timed_out` is set. Zero means no deadline, which is the
/// only way this function can block indefinitely.
ProcessResult execute_and_capture(
    const std::vector<std::string>& arguments,
    std::chrono::milliseconds timeout = std::chrono::milliseconds::zero(),
    ExecutableLookup lookup = ExecutableLookup::AbsolutePath);

/// As execute_and_capture, with `input` as the child's stdin.
///
/// This is how a formula reaches a tool. Linux caps any single argv string at
/// MAX_ARG_STRLEN (128 KiB), and an exec over it fails with E2BIG before the
/// tool runs, so a formula passed with `-f` stops working at that size. The
/// input is written to an in-memory file before the fork, not streamed
/// through a pipe, so it can be any size without deadlocking against the
/// output this call reads, and the timeout behaves exactly as above.
///
/// Throws std::runtime_error if the input file cannot be created or written.
ProcessResult execute_and_capture_with_input(
    const std::vector<std::string>& arguments, const std::string& input,
    std::chrono::milliseconds timeout = std::chrono::milliseconds::zero(),
    ExecutableLookup lookup = ExecutableLookup::AbsolutePath);

/// As execute_and_capture_with_input, but stops reading, and kills the child's
/// process group, as soon as the output is longer than `max_output_bytes`
/// (which must be non-zero), and sets `m_output_capped`. A call whose output
/// fits returns exactly what execute_and_capture_with_input would.
///
/// For a tool whose output can grow without bound against a small input, so
/// that the capture itself, and not the tool, would exhaust memory before the
/// timeout: `ltlfilt --remove-wm` on nested W prints a formula that doubles
/// with each level of nesting. The call never goes to a tool server, whose
/// protocol takes the whole output into memory before the length is known.
ProcessResult execute_and_capture_capped(
    const std::vector<std::string>& arguments, const std::string& input,
    std::size_t max_output_bytes,
    std::chrono::milliseconds timeout = std::chrono::milliseconds::zero(),
    ExecutableLookup lookup = ExecutableLookup::AbsolutePath);

/// Whether the child should be killed when the thread that forked it goes
/// away. PR_SET_PDEATHSIG is tied to the forking *thread*, not to the process,
/// which makes it safe for a call that forks and waits in one place and wrong
/// for anything longer-lived.
///
/// macOS has no mechanism that survives the exec, so the request is made of a
/// reaper process of PEREDUR's own instead (see src/runner/process.cpp), by
/// the parent while the posix_spawn'd child is still suspended. That
/// is a weaker guarantee — it depends on the reaper being alive and
/// schedulable, where the Linux one holds with every thread of PEREDUR wedged
/// — and it is process-scoped rather than thread-scoped. The distinction below
/// is preserved regardless, by registering only the first case: collapsing the
/// two would contain the persistent formaliser child as well, which is the
/// behaviour this enum exists to keep it out of.
enum class ParentDeathPolicy : std::uint8_t {
    /// Set PR_SET_PDEATHSIG, or register with the reaper. Correct only when
    /// the forking thread waits for the child before returning, as
    /// execute_and_capture does.
    KillWithParentThread,
    /// Leave PDEATHSIG unset and register nothing, for a child that outlives
    /// the thread that spawned it. Setting it here would kill the child as
    /// soon as that thread returned — for a lazily-spawned persistent process
    /// that means the first pool worker to touch it. Containment on parent
    /// death is then the owner's teardown to arrange.
    SurviveParentThread,
};

/// A child holding a pipe on each side: the parent writes its stdin and reads
/// its stdout. Both descriptors and the reap belong to the caller.
struct PipedChild {
    pid_t m_pid = -1;
    /// The parent's write end of the child's stdin. Closing it is what the
    /// child sees as end of file.
    int m_write_fd = -1;
    /// The parent's read end of the child's stdout.
    int m_read_fd = -1;
};

/// Forks and execs `arguments` with a pipe onto each of the child's stdin and
/// stdout, applying the same containment as execute_and_capture. Unlike that
/// function it neither writes, reads nor reaps: a bidirectional exchange is the
/// caller's protocol to drive, and how long the child lives is the caller's to
/// decide — hence `policy`.
///
/// Both pipes are created with O_CLOEXEC, without which a fork on any other
/// scoring thread would inherit them and hold this call's ends open past its
/// own exec, so its reader never sees end of file.
///
/// This and execute_and_capture (which execute_and_capture_with_input shares)
/// are the only two spawns a caller can reach, and nothing may add a third
/// outside process.cpp — which holds one more, for the macOS reaper. macOS
/// uses posix_spawn, a fixed 74 ms cheaper per call than a fork from an ASan
/// build, and forks only if it fails. Linux always forks: posix_spawn has no
/// attribute for PR_SET_PDEATHSIG, the one mechanism that stops a killed run
/// from stranding multi-GB tool processes (PR #47).
PipedChild spawn_piped_child(const std::vector<std::string>& arguments,
                             ParentDeathPolicy policy, ExecutableLookup lookup);

/// Applies the child half of the containment policy: puts the child in its own
/// process group, and applies `policy`. Call only between fork() and exec(),
/// where it must stay async-signal-safe; under KillWithParentThread it _exit()s
/// if the parent is already gone. Both forks in process.cpp call it themselves,
/// and they are its only callers. A macOS posix_spawn child never runs it; see
/// spawn_without_fork in process.cpp for how its work is done there.
///
/// `parent_pid` is the caller's own pid, read *before* the fork: that is what
/// "already gone" is tested against. Testing for reparenting to pid 1 instead
/// is wrong wherever this process is itself pid 1, which is the normal case
/// inside a container.
///
/// Note that the new process group is not the terminal's foreground group, so
/// a Ctrl-C no longer reaches the tool directly. Under KillWithParentThread the
/// PDEATHSIG half covers that: the signal kills this process, and the kernel
/// then kills the child.
void harden_child_after_fork(ParentDeathPolicy policy, pid_t parent_pid);

/// Reaps `pid`, giving it `grace` to exit on its own before killing its process
/// group. Returns the child's user+sys CPU seconds. For a child that is asked
/// to shut down cleanly first, such as the formaliser on stdin EOF.
double reap_with_grace(pid_t pid, std::chrono::milliseconds grace);

/// A long-lived server that answers some tools' calls in place of an exec
/// each. There are two, each in a slot of its own: `spot-forkserver`
/// (`tools/spot-forkserver/`) runs a Spot tool's own code in a forked child,
/// and `black-server` (`tools/black-server/`) runs black's solver in its own
/// process. See "Tool subprocesses" in `docs/dev/performance.md`.
struct ToolServer {
    /// The server binary. Empty turns the server off.
    std::string m_path;
    /// The `arguments[0]` values the server answers for, compared whole, so a
    /// tool of the same name from another directory still runs as an exec.
    std::vector<std::string> m_served;
    /// Whether the CPU the server's replies report is the server's own, as
    /// for black-server, which solves in its own process. That CPU reaches
    /// peredur's RUSAGE_CHILDREN once a discarded server is reaped, so it is
    /// then taken back out of ToolServerStats::n_cpu_ns. spot-forkserver's
    /// tools are children of its zygote, which no one reaps.
    bool m_cpu_is_servers = false;
};

/// Which server a ToolServer is.
enum class ToolServerSlot : std::uint8_t { Spot, Black };
inline constexpr std::size_t k_tool_server_slots = 2;

/// Routes every later execute_and_capture_with_input whose `arguments[0]` is
/// in `server.m_served` through a server of @p slot, with the same arguments,
/// input, timeout and cancellation, and a ProcessResult of the same meaning.
/// A call without an input, or with a newline in an argument, still runs as an
/// exec. The other slot is left as it is.
///
/// Servers are pooled, one per concurrent caller and slot. On a timeout or
/// cancellation the server kills or interrupts its running tool and is kept;
/// one that does not answer that kill within two seconds is killed with its
/// tool. A server that dies or breaks the protocol is dropped and the call runs
/// as an exec instead; after three such failures in a row the slot is turned
/// off for the rest of the run, with a warning on stderr. Idle servers of an
/// earlier setting of the slot are killed.
void set_tool_server(ToolServerSlot slot, ToolServer server);

/// Whether @p slot has a server set that has not been turned off by failures.
bool tool_server_active(ToolServerSlot slot);

/// What one slot's server did over the run, for the run manifest.
struct ToolServerStats {
    /// Servers spawned, one per concurrent caller plus one per replacement.
    std::atomic<std::size_t> n_started{0};
    /// Calls the server answered, timeouts included.
    std::atomic<std::size_t> n_requests{0};
    /// Tools killed at a timeout or a cancellation whose server was kept.
    std::atomic<std::size_t> n_killed{0};
    /// Servers killed with their tool at a timeout or a cancellation, because
    /// the server did not answer the kill in time or the call stopped part-way
    /// through a request or a reply.
    std::atomic<std::size_t> n_discarded{0};
    /// Calls that fell back to an exec because a server died or broke the
    /// protocol.
    std::atomic<std::size_t> n_failures{0};
    /// Tool CPU the server's replies reported, in nanoseconds: an integer, so
    /// that concurrent calls add to it without a lock. It reaches no
    /// getrusage(RUSAGE_CHILDREN) of peredur's: spot-forkserver's tool
    /// children are its zygote's, never reaped by peredur, and a black-server
    /// is reaped only when discarded, when the CPU it had reported is taken
    /// back out of here. A timed-out tool's CPU is counted here when its
    /// server was kept, and nowhere when it was not.
    std::atomic<std::uint64_t> n_cpu_ns{0};
};

/// @p slot's counters.
ToolServerStats& tool_server_stats(ToolServerSlot slot);

/// Tool CPU every slot's replies reported, in seconds.
double tool_server_cpu_s();
