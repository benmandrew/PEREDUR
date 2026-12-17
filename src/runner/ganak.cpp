#include "runner/ganak.hpp"

#include <unistd.h>

#include <cassert>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "formula_key.hpp"
#include "prop_formula.hpp"
#include "runner/process.hpp"
#include "solver_calls.hpp"
#include "tool_paths.hpp"

namespace {

// Removes the temporary DIMACS file however the enclosing scope exits.
// run_ganak_on_dimacs throws on a non-zero exit, which otherwise leaks the
// file into the system temp directory for every failed count.
class TempFileGuard {
   public:
    explicit TempFileGuard(std::string path) : m_path(std::move(path)) {}
    ~TempFileGuard() { std::remove(m_path.c_str()); }
    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;
    TempFileGuard(TempFileGuard&&) = delete;
    TempFileGuard& operator=(TempFileGuard&&) = delete;

   private:
    std::string m_path;
};

std::string temp_directory() {
    try {
        return std::filesystem::temp_directory_path().string();
    } catch (const std::filesystem::filesystem_error&) {
        // Keep a deterministic fallback when no system temp directory resolves.
        return "/tmp";
    }
}

std::string write_temporary_dimacs(const std::string& contents) {
    std::string writable_template =
        temp_directory() + "/peredur-formula-XXXXXX";
    std::vector<char> buffer(writable_template.begin(),
                             writable_template.end());
    buffer.push_back('\0');
    const int file_descriptor = mkstemp(buffer.data());
    assert(file_descriptor >= 0);
    close(file_descriptor);
    std::string dimacs_path(buffer.data());
    std::ofstream dimacs_file(dimacs_path);
    assert(dimacs_file.good());
    dimacs_file << contents;
    dimacs_file.close();
    assert(static_cast<bool>(dimacs_file));
    return dimacs_path;
}

Count parse_ganak_exact_count(const std::string& output) {
    const std::string prefix = "c s exact arb int ";
    const std::size_t prefix_position = output.find(prefix);
    if (prefix_position != std::string::npos) {
        const std::size_t number_start = prefix_position + prefix.size();
        std::size_t number_end = number_start;
        while (number_end < output.size() &&
               (std::isdigit(static_cast<unsigned char>(output[number_end])) !=
                0)) {
            ++number_end;
        }
        if (number_end > number_start) {
            const std::string number_text =
                output.substr(number_start, number_end - number_start);
            return parse_count_decimal_or_throw(number_text);
        }
    }
    if (output.find("s UNSATISFIABLE") != std::string::npos) {
        return 0;
    }
    // ganak's output crossed a process boundary and didn't match either
    // expected form: don't let assert() (a no-op in release builds) treat
    // this as success and cache a fabricated count of 0.
    throw std::runtime_error("unrecognized ganak output: " + output);
}

}  // namespace

const ToolPath& ganak_path_source() {
#ifdef GANAK_EXECUTABLE_PATH
    static const ToolPath k_path =
        tool_path_from_env("PEREDUR_GANAK_PATH", GANAK_EXECUTABLE_PATH);
#else
    static const ToolPath k_path;
    assert(false);
#endif
    return k_path;
}

std::string ganak_executable_path() { return ganak_path_source().m_path; }

const ToolVersion& ganak_version() {
    // Ganak has no release number. `--version` prints the commit of each
    // component it links, as `c o Ganak SHA1: <sha>` first.
    static const ToolVersion k_version = probe_tool_version(
        {ganak_executable_path(), "--version"}, "Ganak SHA1:");
    return k_version;
}

Count run_ganak_on_dimacs(const std::string& dimacs_path, unsigned seed,
                          double* cpu_s_out) {
    assert(access(dimacs_path.c_str(), F_OK) == 0);
    const std::string ganak_path = ganak_executable_path();
    assert(access(ganak_path.c_str(), F_OK) == 0);
    const std::vector<std::string> command = {
        ganak_path,
        "--seed",
        std::to_string(seed),
        dimacs_path,
    };
    // Untimed: counting is the fitness function's real work, so a slow count
    // is usually a legitimately hard one rather than a blowup.
    const ProcessResult result =
        execute_and_capture(command, std::chrono::milliseconds::zero());
    if (cpu_s_out != nullptr) {
        *cpu_s_out = result.m_cpu_s;
    }
    if (result.m_exit_code != 0) {
        throw std::runtime_error("ganak exited with code " +
                                 std::to_string(result.m_exit_code));
    }
    return parse_ganak_exact_count(result.m_output);
}

Count run_ganak_on_formula(const std::string& formula, unsigned seed) {
    // The canonical form rather than an `ltlfilt --simplify` pass. Both
    // collapse spellings, and only this one is guaranteed to keep the
    // variable set. The simplifier eliminates a variable wherever a term
    // subsumes another -- SPOT 2.15.1 returns `a` for `a | (a & b)` -- while
    // count_guard_models computed its 2^free_count multiplier from the atoms
    // the HOA label mentions, before the pass, so a dropped variable would
    // undercount the guard by that factor with nothing to catch it.
    // Canonicalisation flattens, orders and deduplicates the operands of a
    // commutative chain and drops double negation, none of which removes an
    // atom. It costs no subprocess either, where the pass cost one exec per
    // distinct spelling.
    const std::string& canonical_formula = formula_key::canonical(formula);
    static std::unordered_map<std::string, Count> cache;
    static std::mutex cache_mutex;
    // Keyed on the canonical renamed form rather than on the caller's
    // spelling. A model count is invariant under a bijection on the atoms --
    // ganak counts over the variables the formula mentions, and the free
    // variables are multiplied back in by count_guard_models outside this
    // cache -- so two guards differing only in operand order, association or
    // atom naming share one exec. Measured over nine specifications the
    // renaming was 20.3% to 49.5% of the execs a run makes, against a key
    // that was the simplifier's output; this one gives up whatever ltlfilt
    // collapsed beyond the canonical form, which no measured specification
    // exercises since every guard they produce is counted in process.
    const std::string key =
        formula_key::renamed(formula) + "|" + std::to_string(seed);
    {
        const std::scoped_lock lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            GanakStats::n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Ganak);
            return found->second;
        }
        GanakStats::n_cache_misses++;
        SolverCallStats::record_call(SolverTool::Ganak);
    }
    const Formula parsed = Formula(canonical_formula);
    const std::string formula_dimacs_path =
        write_temporary_dimacs(parsed.to_dimacs());
    const TempFileGuard dimacs_guard(formula_dimacs_path);
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed_since_start = [&start] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                             start)
            .count();
    };
    double cpu_s = 0.0;
    const Count count = run_ganak_on_dimacs(formula_dimacs_path, seed, &cpu_s);
    const double elapsed = elapsed_since_start();
    const std::scoped_lock lock(cache_mutex);
    GanakStats::total_time_s += elapsed;
    GanakStats::total_cpu_s += cpu_s;
    SolverCallStats::record_cpu(SolverTool::Ganak, cpu_s);
    cache.emplace(key, count);
    return count;
}

Count run_ganak_on_dimacs_text(const std::string& dimacs, unsigned seed) {
    static std::unordered_map<std::string, Count> cache;
    static std::mutex cache_mutex;
    const std::string key = dimacs + "|" + std::to_string(seed);
    {
        const std::scoped_lock lock(cache_mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) {
            GanakStats::n_cache_hits++;
            SolverCallStats::record_cache_hit(SolverTool::Ganak);
            return found->second;
        }
        GanakStats::n_cache_misses++;
        SolverCallStats::record_call(SolverTool::Ganak);
    }
    const std::string dimacs_path = write_temporary_dimacs(dimacs);
    const TempFileGuard dimacs_guard(dimacs_path);
    const auto start = std::chrono::steady_clock::now();
    double cpu_s = 0.0;
    const Count count = run_ganak_on_dimacs(dimacs_path, seed, &cpu_s);
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
            .count();
    const std::scoped_lock lock(cache_mutex);
    GanakStats::total_time_s += elapsed;
    GanakStats::total_cpu_s += cpu_s;
    SolverCallStats::record_cpu(SolverTool::Ganak, cpu_s);
    cache.emplace(key, count);
    return count;
}

GanakTimedCount run_ganak_on_dimacs_text_timed(
    const std::string& dimacs, std::chrono::milliseconds timeout,
    unsigned seed) {
    const std::string dimacs_path = write_temporary_dimacs(dimacs);
    const TempFileGuard dimacs_guard(dimacs_path);
    const std::string ganak_path = ganak_executable_path();
    assert(access(ganak_path.c_str(), F_OK) == 0);
    const ProcessResult result = execute_and_capture(
        {ganak_path, "--seed", std::to_string(seed), dimacs_path}, timeout);
    GanakTimedCount out;
    out.m_wall_s = result.m_wall_s;
    out.m_cpu_s = result.m_cpu_s;
    if (result.m_timed_out) {
        out.m_timed_out = true;
        return out;
    }
    if (result.m_exit_code > 128) {
        out.m_killed = true;
        return out;
    }
    if (result.m_exit_code != 0 || result.m_output_capped) {
        out.m_failed = true;
        return out;
    }
    try {
        out.m_count = parse_ganak_exact_count(result.m_output);
    } catch (const std::runtime_error&) {
        out.m_failed = true;
    }
    return out;
}
