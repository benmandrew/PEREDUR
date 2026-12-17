#include "termination.hpp"

#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>

#include "config.hpp"
#include "posix/descriptors.hpp"

// The watchdog reads the search's counters while the search's threads write
// them, by design (see termination.hpp). Every such read is under
// write_killed_manifest, so ThreadSanitizer is told to accept races whose
// stack holds it. Only a TSan runtime calls this hook; elsewhere it is an
// unused function.
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
extern "C" const char* __tsan_default_suppressions();
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
extern "C" const char* __tsan_default_suppressions() {
    return "race:write_killed_manifest\n";
}

namespace termination {

namespace {

enum class State : std::uint8_t { Running, Finishing, Killed };

std::atomic<State> g_state{State::Running};
std::atomic<const SearchBudget*> g_budget{nullptr};
// Read by the signal handler, so lock-free atomics rather than anything that
// could be mid-update.
std::atomic<int> g_wake_fd{-1};
std::atomic<pid_t> g_pid{0};

static_assert(std::atomic<int>::is_always_lock_free);
static_assert(std::atomic<pid_t>::is_always_lock_free);

// What the manifest names, copied so that the watchdog never reads the
// driver's own copies. Leaked on purpose: the watchdog may still be reading it
// while static destructors run.
struct Identity {
    Config m_cfg;
    std::string m_input_path;
    std::string m_output_dir;
    std::size_t m_seed = 0;
    RepairInput m_input = RepairInput::Fretish;
};

// Async-signal-safe: one write to a pipe, errno restored. The pid check keeps
// a forked child that has not yet exec'd from waking its parent's watchdog.
void on_sigterm(int /*signal_number*/) {
    const int saved_errno = errno;
    const int wake_fd = g_wake_fd.load();
    if (wake_fd >= 0 && getpid() == g_pid.load()) {
        const char byte = 1;
        [[maybe_unused]] const ssize_t written = write(wake_fd, &byte, 1);
    }
    errno = saved_errno;
}

void say(const char* message) {
    const std::string_view text(message);
    [[maybe_unused]] const ssize_t written =
        write(STDERR_FILENO, text.data(), text.size());
}

[[noreturn]] void run_watchdog(const Identity* identity, int read_fd) {
    while (true) {
        char byte = 0;
        const ssize_t got = read(read_fd, &byte, 1);
        if (got == 1) {
            break;
        }
        if (got < 0 && errno == EINTR) {
            continue;
        }
        // The write end never closes, so this is unreachable; waiting on
        // nothing is the safe answer if it ever is.
        while (true) {
            pause();
        }
    }
    State expected = State::Running;
    if (!g_state.compare_exchange_strong(expected, State::Killed)) {
        // The run has claimed run.json and is finishing as it would have.
        while (true) {
            pause();
        }
    }
    say("peredur: SIGTERM, writing a stats-only run.json\n");
    write_killed_manifest(identity->m_output_dir, identity->m_input_path,
                          identity->m_seed, identity->m_cfg, g_budget.load(),
                          identity->m_input);
    // Not exit(): the search's threads are still running, and static
    // destructors would run under them.
    _exit(k_killed_exit_status);
}

}  // namespace

void watch(const Config& cfg, const std::string& input_path,
           const std::string& output_dir, std::size_t seed, RepairInput input) {
    std::array<int, 2> fds{-1, -1};
    if (make_cloexec_pipe(fds) != 0) {
        say("warning: no SIGTERM watchdog; a killed run writes no run.json\n");
        return;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): leaked, see Identity.
    const auto* identity =
        new Identity{cfg, input_path, output_dir, seed, input};
    g_pid.store(getpid());
    g_wake_fd.store(fds[1]);
    std::thread(run_watchdog, identity, fds[0]).detach();
    struct sigaction action{};
    action.sa_handler = on_sigterm;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &action, nullptr);
}

void finish() {
    State expected = State::Running;
    if (g_state.compare_exchange_strong(expected, State::Finishing) ||
        expected == State::Finishing) {
        return;
    }
    // The watchdog is writing the killed manifest and ends the process.
    while (true) {
        pause();
    }
}

SearchScope::SearchScope(const SearchBudget& budget) {
    g_budget.store(&budget);
}

SearchScope::~SearchScope() { finish(); }

}  // namespace termination
