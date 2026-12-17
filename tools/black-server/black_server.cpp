// black-server: answers black's `solve` calls in one long-lived process, so a
// query skips black's exec, its dynamic loading and the first-touch page
// faults of a fresh heap, which together cost more than most solves. The
// design and its measurements are in "black server" in
// docs/dev/performance.md; src/runner/tool_server.cpp is the only client.
//
// It speaks spot-forkserver's protocol (tools/spot-forkserver), on stdin and
// stdout:
//   ready    "ready\n", once, after start-up;
//   request  "<argc>\n", argc lines of argv (argv[0] is the black binary the
//            call would have run), "<input_length>\n", then that many bytes
//            of stdin;
//   reply    "<exit_code> <cpu_us> <output_length>\n", then the output black
//            would have printed on stdout and stderr;
//   kill     "k\n", sent by the client after a request whose deadline has
//            passed. The solve is interrupted and the reply is that of a
//            black killed by SIGKILL: exit code 137 and no output, which is
//            what an exec gives, since black prints only once it has an
//            answer. A kill that arrives after the reply is ignored.
//
// Two argument shapes are answered in this process, the two that
// src/runner/black.cpp sends: `solve -t N -` and `solve -m -o json -t N -`,
// for a formula of propositional LTL. The answer is computed by libblack's
// own solver, and printed as black's frontend (src/frontend/src/solve.cpp of
// black 25.09.0) prints it. Anything else, such as a syntax error or a
// first-order formula, runs as an exec of argv[0], so its answer and its
// message are black's own.
//
// black's `-t` starts a detached thread per solve that sleeps out the
// timeout and then interrupts the solver, holding the solver's state alive
// until it wakes. A server answering a query every few milliseconds would
// gather hundreds of them. The server passes no timeout to the solver and
// interrupts it from its own monitor thread instead, at the same point:
// the timeout runs from when the solver has built its encoding.
//
// Threads: the main thread runs requests. The monitor thread is the only
// reader of stdin. It parses requests and hands them over, and while one runs
// it interrupts the solver at the timeout or at a kill, and kills the whole
// process group when the client hangs up, since stdin is the pipe whose write
// end lives in peredur and the kernel closes it however peredur dies.

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <black/logic/logic.hpp>
#include <black/logic/parser.hpp>
#include <black/logic/prettyprint.hpp>
#include <black/solver/solver.hpp>
#include <black/support/config.hpp>

extern char** environ;  // NOLINT(readability-redundant-declaration)

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t k_max_args = 4096;
constexpr int k_unserved_exit = 127;
constexpr int k_killed_exit = 128 + SIGKILL;
// Buffers above this are freed after the reply, so an idle server holds no
// more than this for a past large call.
constexpr std::size_t k_keep_bytes = std::size_t{1} << 20;

bool write_all(int file_fd, const char* data, std::size_t size) {
    while (size > 0) {
        const ssize_t written = write(file_fd, data, size);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            return false;
        }
        data += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

std::int64_t thread_cpu_us() {
    struct timespec now{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
    return (static_cast<std::int64_t>(now.tv_sec) * 1000000) +
           (now.tv_nsec / 1000);
}

std::int64_t rusage_cpu_us(const struct rusage& usage) {
    const std::int64_t user_us =
        (static_cast<std::int64_t>(usage.ru_utime.tv_sec) * 1000000) +
        usage.ru_utime.tv_usec;
    const std::int64_t sys_us =
        (static_cast<std::int64_t>(usage.ru_stime.tv_sec) * 1000000) +
        usage.ru_stime.tv_usec;
    return user_us + sys_us;
}

struct Request {
    std::vector<std::string> m_args;
    std::string m_input;
};

struct Reply {
    int m_exit_code = 0;
    std::int64_t m_cpu_us = 0;
    std::string m_output;
};

// Everything the two threads share, under m_mutex.
class Shared {
   public:
    std::mutex m_mutex;
    std::condition_variable m_wake_main;
    std::deque<Request> m_requests;
    // From the request's arrival to its reply, so that a kill which comes
    // before the main thread has taken the request still counts.
    bool m_busy = false;
    bool m_killed = false;
    // Set when the client's stdin ended without a hang-up, as for a file of
    // requests: the server exits once the requests read are answered.
    bool m_at_end = false;
    black::solver* m_solver = nullptr;
    std::optional<Clock::time_point> m_deadline;
    pid_t m_child = -1;
    // Written by the main thread to make the monitor recompute its poll.
    int m_nudge_write = -1;
    int m_nudge_read = -1;

    void nudge() const {
        const char byte = 'n';
        [[maybe_unused]] const ssize_t written = write(m_nudge_write, &byte, 1);
    }
};

// Kills this server's process group, itself and any exec it is running
// included. Only as the group's leader, since a server started without a group
// of its own would otherwise kill its client's.
[[noreturn]] void kill_own_group(pid_t child) {
    if (child > 0) {
        kill(child, SIGKILL);
    }
    if (getpgrp() == getpid()) {
        killpg(getpid(), SIGKILL);
    }
    _exit(1);
}

// Requests and kills as they arrive on stdin, through a buffer.
class FrameParser {
   public:
    void append(const char* data, std::size_t size) {
        m_buffer.append(data, size);
    }

    enum class Frame : std::uint8_t { None, Kill, Request, Broken };

    // The next whole frame in the buffer, or None while one is incomplete.
    Frame next(Request& out) {
        std::size_t cursor = m_offset;
        std::string line;
        if (!line_at(cursor, line)) {
            return Frame::None;
        }
        if (line == "k") {
            m_offset = cursor;
            return Frame::Kill;
        }
        char* end = nullptr;
        const std::uint64_t argc = std::strtoull(line.c_str(), &end, 10);
        if (end == line.c_str() || *end != '\0' || argc == 0 ||
            argc > k_max_args) {
            return Frame::Broken;
        }
        std::vector<std::string> args;
        args.reserve(argc);
        for (std::uint64_t idx = 0; idx < argc; ++idx) {
            if (!line_at(cursor, line)) {
                return Frame::None;
            }
            args.push_back(line);
        }
        if (!line_at(cursor, line)) {
            return Frame::None;
        }
        const std::uint64_t input_size = std::strtoull(line.c_str(), &end, 10);
        if (end == line.c_str() || *end != '\0') {
            return Frame::Broken;
        }
        if (m_buffer.size() - cursor < input_size) {
            return Frame::None;
        }
        out.m_args = std::move(args);
        out.m_input.assign(m_buffer, cursor, input_size);
        m_offset = cursor + input_size;
        compact();
        return Frame::Request;
    }

   private:
    bool line_at(std::size_t& cursor, std::string& out) const {
        const std::size_t newline = m_buffer.find('\n', cursor);
        if (newline == std::string::npos) {
            return false;
        }
        out.assign(m_buffer, cursor, newline - cursor);
        cursor = newline + 1;
        return true;
    }

    void compact() {
        m_buffer.erase(0, m_offset);
        m_offset = 0;
        if (m_buffer.empty() && m_buffer.capacity() > k_keep_bytes) {
            std::string().swap(m_buffer);
        }
    }

    std::string m_buffer;
    std::size_t m_offset = 0;
};

// Under the lock: a kill for the request in hand, whether or not it runs yet.
void take_kill(Shared& shared) {
    if (!shared.m_busy) {
        // A kill that crossed its request's reply.
        return;
    }
    shared.m_killed = true;
    if (shared.m_solver != nullptr) {
        shared.m_solver->interrupt();
    }
    if (shared.m_child > 0) {
        // Not reaped until the main thread's wait4, so the pid is its own.
        kill(shared.m_child, SIGKILL);
    }
}

// Under the lock: black's own `-t` firing.
void take_deadline(Shared& shared) {
    if (shared.m_deadline.has_value() && Clock::now() >= *shared.m_deadline) {
        shared.m_deadline.reset();
        if (shared.m_solver != nullptr) {
            shared.m_solver->interrupt();
        }
    }
}

int poll_timeout_ms(Shared& shared) {
    const std::scoped_lock lock(shared.m_mutex);
    take_deadline(shared);
    if (!shared.m_deadline.has_value()) {
        return -1;
    }
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(
        *shared.m_deadline - Clock::now());
    return static_cast<int>(std::max<std::int64_t>(left.count(), 0));
}

// Parses what has arrived into requests and kills. False on a frame the
// client could not have written.
bool take_frames(Shared& shared, FrameParser& parser) {
    Request request;
    while (true) {
        const FrameParser::Frame frame = parser.next(request);
        if (frame == FrameParser::Frame::None) {
            return true;
        }
        if (frame == FrameParser::Frame::Broken) {
            return false;
        }
        const std::scoped_lock lock(shared.m_mutex);
        if (frame == FrameParser::Frame::Kill) {
            take_kill(shared);
            continue;
        }
        shared.m_busy = true;
        shared.m_requests.push_back(std::move(request));
        shared.m_wake_main.notify_one();
    }
}

// The monitor thread; see the file comment.
void monitor(Shared& shared, bool stdin_hangs_up) {
    FrameParser parser;
    std::array<char, 65536> chunk{};
    std::array<pollfd, 2> watch{};
    while (true) {
        watch[0] = {.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
        watch[1] = {.fd = shared.m_nudge_read, .events = POLLIN, .revents = 0};
        if (poll(watch.data(), watch.size(), poll_timeout_ms(shared)) < 0 &&
            errno != EINTR) {
            break;
        }
        if (watch[1].revents != 0) {
            [[maybe_unused]] const ssize_t got =
                read(shared.m_nudge_read, chunk.data(), chunk.size());
        }
        if (watch[0].revents == 0) {
            continue;
        }
        const ssize_t got = read(STDIN_FILENO, chunk.data(), chunk.size());
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            break;
        }
        parser.append(chunk.data(), static_cast<std::size_t>(got));
        if (!take_frames(shared, parser)) {
            break;
        }
    }
    // End of input. From a pipe, the client is gone, and so must be anything
    // still running for it; from a file, the requests read are answered first.
    const std::scoped_lock lock(shared.m_mutex);
    if (stdin_hangs_up && (shared.m_busy || !shared.m_requests.empty())) {
        kill_own_group(shared.m_child);
    }
    shared.m_at_end = true;
    shared.m_wake_main.notify_one();
}

// --- black's frontend, as solve.cpp prints -------------------------------

// The propositions under `f`, as solve.cpp's relevant_props collects them.
void relevant_props(black::formula formula,
                    std::unordered_set<black::proposition>& props) {
    for_each_child(
        formula,
        black::overloaded{
            [&](black::formula child) {
                child.match(
                    [&](black::proposition prop) { props.insert(prop); },
                    [&](black::otherwise) { relevant_props(child, props); });
            },
            [](black::otherwise) {}});
}

const char* tribool_name(black::tribool value) {
    if (value == black::tribool::undef) {
        return "undef";
    }
    return value == true ? "true" : "false";
}

// solve.cpp's json(), without validity or unsat cores, which the server
// never answers. Its result line reads UNSAT for an undecided solve too,
// since it tests a bool against tribool::undef.
std::string json_output(black::tribool result, black::solver& solver,
                        black::formula formula) {
    const std::optional<black::model> model =
        result == true ? solver.model() : std::nullopt;
    const bool model_exists = model.has_value();
    std::string out = "{\n";
    out += R"(    "result": ")";
    out += result == true ? "SAT" : "UNSAT";
    out += "\",\n";
    out += "    \"k\": " + std::to_string(solver.last_bound()) +
           (model_exists ? "," : "") + "\n";
    if (model.has_value()) {
        std::unordered_set<black::proposition> props;
        relevant_props(formula, props);
        out += "    \"model\": {\n";
        out += "        \"size\": " + std::to_string(model->size()) + ",\n";
        out += "        \"loop\": " + std::to_string(model->loop()) + ",\n";
        out += "        \"states\": [\n";
        for (std::size_t step = 0; step < model->size(); ++step) {
            out += "            {\n";
            std::size_t idx = 0;
            for (const black::proposition prop : props) {
                out += "                \"";
                out += black::to_string(prop);
                out += "\": \"";
                out += tribool_name(model->value(prop, step));
                out += "\"";
                out += idx < props.size() - 1 ? ",\n" : "\n";
                ++idx;
            }
            out += "            }";
            out += step < model->size() - 1 ? ",\n" : "\n";
        }
        out += "        ]\n";
        out += "    }\n";
    }
    out += "}\n";
    return out;
}

// solve.cpp's readable(), without models, validity or unsat cores.
std::string readable_output(black::tribool result,
                            const black::solver& solver) {
    if (result == black::tribool::undef) {
        return "UNKNOWN (stopped at k = " +
               std::to_string(solver.last_bound()) + ")\n";
    }
    return result == true ? "SAT\n" : "UNSAT\n";
}

// A request in one of the two shapes answered here.
struct SolveCall {
    bool m_json = false;
    std::chrono::seconds m_timeout{0};
};

std::optional<std::chrono::seconds> parse_seconds(const std::string& text) {
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos) {
        return std::nullopt;
    }
    return std::chrono::seconds{std::stoll(text)};
}

std::optional<SolveCall> served_shape(const std::vector<std::string>& args) {
    using Args = std::vector<std::string>;
    const Args plain{"solve", "-t", "", "-"};
    const Args json{"solve", "-m", "-o", "json", "-t", "", "-"};
    for (const Args* shape : {&plain, &json}) {
        if (args.size() != shape->size() + 1) {
            continue;
        }
        const std::size_t value_at = shape->size() - 2;
        bool same = true;
        for (std::size_t idx = 0; idx < shape->size() && same; ++idx) {
            same = idx == value_at || args[idx + 1] == (*shape)[idx];
        }
        const std::optional<std::chrono::seconds> timeout =
            parse_seconds(args[value_at + 1]);
        if (same && timeout.has_value()) {
            return SolveCall{.m_json = shape == &json, .m_timeout = *timeout};
        }
    }
    return std::nullopt;
}

bool first_order(black::formula formula) {
    using black::syntax_element;
    return has_any_element_of(
        formula, syntax_element::atom, syntax_element::equal,
        syntax_element::distinct, syntax_element::less_than,
        syntax_element::less_than_equal, syntax_element::greater_than,
        syntax_element::greater_than_equal, syntax_element::exists,
        syntax_element::forall);
}

// Clears the solver the monitor may interrupt before it goes out of scope.
class SolverRegistration {
   public:
    explicit SolverRegistration(Shared& shared) : m_shared(shared) {}
    ~SolverRegistration() {
        const std::scoped_lock lock(m_shared.m_mutex);
        m_shared.m_solver = nullptr;
        m_shared.m_deadline.reset();
    }
    SolverRegistration(const SolverRegistration&) = delete;
    SolverRegistration& operator=(const SolverRegistration&) = delete;
    SolverRegistration(SolverRegistration&&) = delete;
    SolverRegistration& operator=(SolverRegistration&&) = delete;

   private:
    Shared& m_shared;
};

// The answer black's frontend gives, or nullopt for a formula it would treat
// in some way the server does not copy, which then runs as an exec.
// Whether black reported an error through one of its error callbacks.
class ErrorSeen {
   public:
    std::function<void(const std::string&)> handler() {
        return [this](const std::string&) { m_seen = true; };
    }
    [[nodiscard]] bool seen() const { return m_seen; }

   private:
    bool m_seen = false;
};

std::optional<std::string> solve_here(Shared& shared, const SolveCall& call,
                                      const std::string& input) {
    black::alphabet sigma;
    ErrorSeen errors;
    std::istringstream text{input};
    const std::optional<black::formula> formula =
        black::parse_formula(sigma, text, errors.handler());
    if (!formula.has_value() || errors.seen()) {
        return std::nullopt;
    }
    black::scope scope{sigma};
    scope.set_default_sort(sigma.named_sort("default"));
    if (!scope.type_check(*formula, errors.handler()) || errors.seen() ||
        !black::solver::check_syntax(*formula, errors.handler()) ||
        errors.seen() || first_order(*formula)) {
        return std::nullopt;
    }
    black::solver solver;
    solver.set_sat_backend(BLACK_DEFAULT_BACKEND);
    const SolverRegistration registration(shared);
    // The encoding is built and the SAT solver made just before this trace,
    // which is where black's own -t starts its clock.
    solver.set_tracer(
        [&shared, &solver, call](const black::solver::trace_t& trace) {
            if (trace.type != black::solver::trace_t::nnf) {
                return;
            }
            const std::scoped_lock lock(shared.m_mutex);
            shared.m_solver = &solver;
            if (shared.m_killed) {
                solver.interrupt();
                return;
            }
            shared.m_deadline = Clock::now() + call.m_timeout;
            shared.nudge();
        });
    const black::tribool result = solver.solve(
        scope, *formula, false, std::numeric_limits<std::size_t>::max(),
        std::nullopt, false);
    return call.m_json ? json_output(result, solver, *formula)
                       : readable_output(result, solver);
}

int exit_code_of(int wait_status) {
    if (WIFEXITED(wait_status)) {
        return WEXITSTATUS(wait_status);
    }
    if (WIFSIGNALED(wait_status)) {
        return 128 + WTERMSIG(wait_status);
    }
    return -1;
}

// Runs the request as an exec of argv[0], with the input on stdin and stdout
// and stderr merged, as the client's exec would.
Reply run_exec(Shared& shared, const Request& request) {
    Reply reply;
    const int input_fd = memfd_create("black-server-input", MFD_CLOEXEC);
    const int output_fd = memfd_create("black-server-output", MFD_CLOEXEC);
    if (input_fd < 0 || output_fd < 0 ||
        !write_all(input_fd, request.m_input.data(), request.m_input.size()) ||
        lseek(input_fd, 0, SEEK_SET) != 0) {
        reply.m_exit_code = k_unserved_exit;
        reply.m_output = "black-server: cannot set up an exec\n";
        return reply;
    }
    std::vector<char*> argv;
    argv.reserve(request.m_args.size() + 1);
    for (const std::string& arg : request.m_args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input_fd, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output_fd, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, output_fd, STDERR_FILENO);
    pid_t child = -1;
    int spawned = 0;
    {
        const std::scoped_lock lock(shared.m_mutex);
        spawned = shared.m_killed ? -1
                                  : posix_spawn(&child, argv[0], &actions,
                                                nullptr, argv.data(), environ);
        shared.m_child = spawned == 0 ? child : -1;
    }
    posix_spawn_file_actions_destroy(&actions);
    close(input_fd);
    if (spawned != 0) {
        close(output_fd);
        reply.m_exit_code = spawned < 0 ? k_killed_exit : k_unserved_exit;
        return reply;
    }
    int status = 0;
    struct rusage usage{};
    while (wait4(child, &status, 0, &usage) < 0 && errno == EINTR) {
    }
    {
        const std::scoped_lock lock(shared.m_mutex);
        shared.m_child = -1;
    }
    reply.m_exit_code = exit_code_of(status);
    reply.m_cpu_us = rusage_cpu_us(usage);
    const off_t size = lseek(output_fd, 0, SEEK_END);
    reply.m_output.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
    if (!reply.m_output.empty() &&
        pread(output_fd, reply.m_output.data(), reply.m_output.size(), 0) !=
            static_cast<ssize_t>(reply.m_output.size())) {
        reply.m_output.clear();
    }
    close(output_fd);
    return reply;
}

Reply answer(Shared& shared, const Request& request) {
    const std::optional<SolveCall> call = served_shape(request.m_args);
    if (call.has_value()) {
        const std::int64_t cpu_before = thread_cpu_us();
        std::optional<std::string> output;
        try {
            output = solve_here(shared, *call, request.m_input);
        } catch (const std::exception&) {
            output.reset();
        }
        if (output.has_value()) {
            return Reply{.m_exit_code = 0,
                         .m_cpu_us = thread_cpu_us() - cpu_before,
                         .m_output = std::move(*output)};
        }
    }
    return run_exec(shared, request);
}

bool send(const Reply& reply) {
    const std::string header = std::to_string(reply.m_exit_code) + " " +
                               std::to_string(reply.m_cpu_us) + " " +
                               std::to_string(reply.m_output.size()) + "\n";
    return write_all(STDOUT_FILENO, header.data(), header.size()) &&
           write_all(STDOUT_FILENO, reply.m_output.data(),
                     reply.m_output.size());
}

// Warms the solver's first-use costs, so that no call pays them.
void warm_up() {
    black::alphabet sigma;
    const std::optional<black::formula> formula =
        black::parse_formula(sigma, "G (a -> F !a)");
    if (!formula.has_value()) {
        return;
    }
    black::scope scope{sigma};
    scope.set_default_sort(sigma.named_sort("default"));
    if (!scope.type_check(*formula, [](const auto&) {})) {
        return;
    }
    black::solver solver;
    solver.set_sat_backend(BLACK_DEFAULT_BACKEND);
    [[maybe_unused]] const black::tribool result =
        solver.solve(scope, *formula);
}

int serve() {
    Shared shared;
    std::array<int, 2> nudge{-1, -1};
    if (pipe2(nudge.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        std::perror("black-server: pipe");
        return 1;
    }
    shared.m_nudge_read = nudge[0];
    shared.m_nudge_write = nudge[1];
    struct stat stdin_stat{};
    const bool stdin_hangs_up = fstat(STDIN_FILENO, &stdin_stat) != 0 ||
                                S_ISFIFO(stdin_stat.st_mode) ||
                                S_ISSOCK(stdin_stat.st_mode);
    warm_up();
    if (!write_all(STDOUT_FILENO, "ready\n", 6)) {
        return 1;
    }
    std::thread watcher(monitor, std::ref(shared), stdin_hangs_up);
    watcher.detach();
    while (true) {
        Request request;
        {
            std::unique_lock lock(shared.m_mutex);
            shared.m_wake_main.wait(lock, [&shared] {
                return !shared.m_requests.empty() || shared.m_at_end;
            });
            if (shared.m_requests.empty()) {
                return 0;
            }
            request = std::move(shared.m_requests.front());
            shared.m_requests.pop_front();
        }
        Reply reply = answer(shared, request);
        {
            const std::scoped_lock lock(shared.m_mutex);
            if (shared.m_killed) {
                reply.m_exit_code = k_killed_exit;
                reply.m_output.clear();
            }
            shared.m_killed = false;
            shared.m_busy = !shared.m_requests.empty();
        }
        if (!send(reply)) {
            return 0;
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        std::fprintf(stderr,
                     "usage: %s\n"
                     "Answers black solve requests on stdin; see "
                     "tools/black-server/black_server.cpp.\n",
                     argv[0]);
        return 2;
    }
    return serve();
}
