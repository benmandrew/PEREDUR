#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "posix/descriptors.hpp"
#include "read_until_eof.hpp"
#include "runner/black.hpp"
#include "runner/process.hpp"
#include "runner/tool_paths.hpp"
#include "test_registry.hpp"
#include "test_support.hpp"

namespace {

constexpr std::string_view k_test_suite = "black_server_runner";

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr milliseconds k_budget{60'000};

ToolServerStats& black_stats() {
    return tool_server_stats(ToolServerSlot::Black);
}

// A build that took black from PATH, or macOS, has nothing here to test.
bool have_server() { return !black_server_path_source().m_path.empty(); }

// The server on for one test. Off again afterwards, so every later suite in
// the process runs black as an exec, as it always has.
class ServerOn {
   public:
    ServerOn() {
        expect(configure_black_server(true),
               "black server: configure_black_server(true) turns it on");
    }
    ~ServerOn() { configure_black_server(false); }
    ServerOn(const ServerOn&) = delete;
    ServerOn& operator=(const ServerOn&) = delete;
    ServerOn(ServerOn&&) = delete;
    ServerOn& operator=(ServerOn&&) = delete;
};

std::vector<std::string> plain_solve(const std::string& seconds = "10") {
    return {black_executable_path(), "solve", "-t", seconds, "-"};
}

std::vector<std::string> model_solve() {
    return {
        black_executable_path(), "solve", "-m", "-o", "json", "-t", "10", "-"};
}

ProcessResult served(const std::vector<std::string>& arguments,
                     const std::string& input,
                     milliseconds timeout = k_budget) {
    return execute_and_capture_with_input(arguments, input, timeout);
}

// The exec of the same call, with the server still on. SearchPath is never
// served, and execvp of a path containing a slash execs that path as execv
// does.
ProcessResult execed(const std::vector<std::string>& arguments,
                     const std::string& input) {
    return execute_and_capture_with_input(arguments, input, k_budget,
                                          ExecutableLookup::SearchPath);
}

// G a & F(X^100 !a): unsatisfiable, and black proves it only by unrolling a
// hundred steps, which takes minutes.
std::string slow_formula() {
    std::string formula = "G a & F(";
    for (int step = 0; step < 100; ++step) {
        formula += "X ";
    }
    return formula + "!a)";
}

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start)
        .count();
}

// Whether the process group led by `leader` has emptied within five seconds.
bool group_gone(pid_t leader) {
    for (int attempt = 0; attempt < 500; ++attempt) {
        if (killpg(leader, 0) != 0 && errno == ESRCH) {
            return true;
        }
        std::this_thread::sleep_for(milliseconds{10});
    }
    killpg(leader, SIGKILL);
    return false;
}

// Reaps `pid` within five seconds, returning its wait status, or -1.
int reap_within(pid_t pid) {
    for (int attempt = 0; attempt < 500; ++attempt) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid) {
            return status;
        }
        std::this_thread::sleep_for(milliseconds{10});
    }
    killpg(pid, SIGKILL);
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return -1;
}

// black prints a model's propositions in the order of a hash set, which
// follows the heap, so two runs of one query can order them differently.
// A JSON object compares by its keys, whatever their order.
bool same_answer(const ProcessResult& left, const ProcessResult& right) {
    if (left.m_exit_code != right.m_exit_code) {
        return false;
    }
    if (left.m_output == right.m_output) {
        return true;
    }
    const nlohmann::json left_json =
        nlohmann::json::parse(left.m_output, nullptr, false);
    const nlohmann::json right_json =
        nlohmann::json::parse(right.m_output, nullptr, false);
    return !left_json.is_discarded() && left_json == right_json;
}

}  // namespace

TEST(test_black_server_answers_as_its_exec) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const std::vector<std::string> formulae = {
        "a",
        "G (a -> F b)",
        "G a & F !a",
        "(G F a) & (G F !a) & G (a -> X b)",
        "True",
        "False",
        "a U (b & X c)",
        "G (req -> F grant) & G (grant -> X !grant) & F req",
    };
    const std::size_t requests_before = black_stats().n_requests.load();
    std::size_t calls = 0;
    for (const std::string& formula : formulae) {
        for (const std::vector<std::string>& arguments :
             {plain_solve(), model_solve()}) {
            const ProcessResult answer = served(arguments, formula);
            const ProcessResult expected = execed(arguments, formula);
            ++calls;
            expect(!answer.m_timed_out && same_answer(answer, expected),
                   "black server: '" + formula +
                       "' answered as black's exec: " + answer.m_output +
                       " against " + expected.m_output);
        }
    }
    expect(black_stats().n_requests.load() == requests_before + calls,
           "black server: every call went to the server");
}

// A formula black rejects, or a call in a shape the server does not answer
// itself, runs as an exec inside the server, so its message is black's own.
TEST(test_black_server_execs_what_it_does_not_answer) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const std::vector<std::pair<std::vector<std::string>, std::string>> calls =
        {{plain_solve(), "G ("},
         {model_solve(), "a &"},
         {{black_executable_path(), "solve", "-m", "-t", "10", "-"}, "G F a"},
         {{black_executable_path(), "--version"}, ""}};
    for (const auto& [arguments, input] : calls) {
        const ProcessResult answer = served(arguments, input);
        const ProcessResult expected = execed(arguments, input);
        expect(answer.m_exit_code == expected.m_exit_code &&
                   answer.m_output == expected.m_output,
               "black server: " + arguments[1] + " on '" + input +
                   "' answered as black's exec: " + answer.m_output +
                   " against " + expected.m_output);
    }
}

// black's own -t, which the server applies by interrupting the solver.
TEST(test_black_server_applies_blacks_timeout) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const auto start = Clock::now();
    const ProcessResult result =
        served(plain_solve("1"), slow_formula(), milliseconds{20'000});
    expect(!result.m_timed_out && result.m_exit_code == 0 &&
               result.m_output.rfind("UNKNOWN (stopped at k = ", 0) == 0,
           "black server: -t 1 stops the solve as black's does: " +
               result.m_output);
    expect(elapsed_ms(start) < 10'000.0, "black server: -t 1 fires on time");
}

TEST(test_black_server_timeout_interrupts_and_keeps_the_server) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const std::size_t started_before = black_stats().n_started.load();
    const std::size_t killed_before = black_stats().n_killed.load();
    const std::size_t discarded_before = black_stats().n_discarded.load();
    const auto start = Clock::now();
    const ProcessResult result =
        served(plain_solve("600"), slow_formula(), milliseconds{300});
    expect(result.m_timed_out, "black server: a slow call times out");
    expect(result.m_exit_code == 128 + SIGKILL && result.m_output.empty(),
           "black server: a timed-out call reports the kill, as an exec's "
           "does");
    expect(elapsed_ms(start) < 10'000.0,
           "black server: the timeout fires on time");
    expect(black_stats().n_killed.load() == killed_before + 1 &&
               black_stats().n_discarded.load() == discarded_before,
           "black server: the server interrupts its solve and is kept");

    const ProcessResult after = served(plain_solve(), "a");
    expect(after.m_exit_code == 0 && after.m_output == "SAT\n",
           "black server: the call after a timeout is answered");
    expect(black_stats().n_started.load() == started_before + 1,
           "black server: the server that was interrupted answers the next "
           "call");
}

TEST(test_black_server_cancel_interrupts_and_raises) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const std::size_t killed_before = black_stats().n_killed.load();
    std::atomic<bool> cancel{false};
    bool raised = false;
    const auto start = Clock::now();
    {
        const ExecCancelScope scope(cancel);
        std::thread canceller([&cancel] {
            std::this_thread::sleep_for(milliseconds{200});
            cancel.store(true);
        });
        try {
            (void)served(plain_solve("600"), slow_formula());
        } catch (const ExecCancelled&) {
            raised = true;
        }
        canceller.join();
    }
    expect(raised, "black server: a cancelled call raises ExecCancelled");
    expect(black_stats().n_killed.load() == killed_before + 1,
           "black server: a cancellation interrupts the solve and keeps the "
           "server");
    expect(elapsed_ms(start) < 5'000.0,
           "black server: cancellation interrupts the solve promptly");
    const ProcessResult after = served(plain_solve(), "a");
    expect(after.m_exit_code == 0 && after.m_output == "SAT\n",
           "black server: the call after a cancellation is answered");
}

// A served solve's CPU is the server's own, so it reaches the stats from the
// reply and leaves them again when the server is discarded and reaped.
TEST(test_black_server_cpu_is_counted_once) {
    if (!have_server()) {
        return;
    }
    const ServerOn server;
    const std::uint64_t cpu_before = black_stats().n_cpu_ns.load();
    const ProcessResult result =
        served(plain_solve(), "G (a -> F b) & G (b -> F !a)");
    expect(result.m_exit_code == 0 && result.m_cpu_s > 0.0,
           "black server: a served solve reports its CPU");
    expect(black_stats().n_cpu_ns.load() > cpu_before,
           "black server: the reply's CPU reaches the stats");
    // Turning the slot off discards the idle server and reaps it.
    configure_black_server(false);
    expect(black_stats().n_cpu_ns.load() == cpu_before,
           "black server: a reaped server's reported CPU leaves the stats");
}

// End of file on the server's stdin is how it learns the client has gone,
// whether it is idle or solving.
TEST(test_black_server_exits_on_end_of_input) {
    if (!have_server()) {
        return;
    }
    const std::string path = black_server_path_source().m_path;
    const PipedChild idle =
        spawn_piped_child({path}, ParentDeathPolicy::SurviveParentThread,
                          ExecutableLookup::AbsolutePath);
    close(idle.m_write_fd);
    // Not const: macOS's WIFEXITED and WEXITSTATUS cast away const, which
    // -Wcast-qual rejects.
    // NOLINTNEXTLINE(misc-const-correctness)
    int idle_status = reap_within(idle.m_pid);
    close(idle.m_read_fd);
    expect(idle_status >= 0 && WIFEXITED(idle_status) &&
               WEXITSTATUS(idle_status) == 0,
           "black server: an idle server exits 0 at end of input");

    const PipedChild busy =
        spawn_piped_child({path}, ParentDeathPolicy::SurviveParentThread,
                          ExecutableLookup::AbsolutePath);
    const std::string formula = slow_formula();
    const std::string request = "5\n" + black_executable_path() +
                                "\nsolve\n-t\n600\n-\n" +
                                std::to_string(formula.size()) + "\n" + formula;
    expect(write_all(busy.m_write_fd, request.data(), request.size()),
           "black server: the slow request is written");
    std::this_thread::sleep_for(milliseconds{300});
    close(busy.m_write_fd);
    const int busy_status = reap_within(busy.m_pid);
    close(busy.m_read_fd);
    expect(busy_status >= 0,
           "black server: a server running a solve exits at end of input");
    expect(group_gone(busy.m_pid),
           "black server: nothing of the server's outlives it");
}

// SIGKILL leaves peredur no teardown. The kernel closing the server's stdin
// is all the server sees, and it has to go with its solve.
TEST(test_a_killed_client_leaves_no_black_server) {
    if (!have_server()) {
        return;
    }
    const PipedChild helper = spawn_piped_child(
        {PEREDUR_CONTAINED_CHILD_HELPER, "--server",
         black_server_path_source().m_path, black_executable_path()},
        ParentDeathPolicy::SurviveParentThread, ExecutableLookup::AbsolutePath);
    const std::pair<std::string, bool> report =
        read_until_eof(helper.m_read_fd, milliseconds{10'000});
    close(helper.m_write_fd);
    close(helper.m_read_fd);
    if (report.second || report.first.empty()) {
        killpg(helper.m_pid, SIGKILL);
        waitpid(helper.m_pid, nullptr, 0);
        fail("black server: the helper never reported its server's pid");
    }
    const auto server_pid = static_cast<pid_t>(std::stoi(report.first));
    // Long enough for the server to have started the solve.
    std::this_thread::sleep_for(milliseconds{300});
    expect(killpg(server_pid, 0) == 0,
           "black server: the helper's server is running");
    kill(helper.m_pid, SIGKILL);
    waitpid(helper.m_pid, nullptr, 0);
    expect(group_gone(server_pid),
           "black server: SIGKILL of its client left the server running");
}
