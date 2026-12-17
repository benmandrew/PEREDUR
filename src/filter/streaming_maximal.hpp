#pragma once

// The implication filter run during the search rather than after it, over the
// accumulated repairs, for `maximal.tsv`. At the end of the run finish_gated
// (genetic/output_gate.hpp) pushes the final population's gated members and
// reads the maximal set with snapshot(), which is the maximal set of the
// accumulator and the final population together and so the set the output
// is climbed from. The climbed results are pushed after it, and what finish()
// returns is the output. Each accumulated repair is pushed as the accumulator
// finds it, and a coordinator thread merges whatever has queued into the
// maximal set so far, one `antichain::merge_subsumed` call per batch. Its pool
// tasks go out on the background queue, so the search's own regions, on the
// foreground queue, are never kept waiting for a queued implication check, only
// for one a worker already holds. What is left for the end of the run is the
// last batch.
//
// Nothing is deleted. Every accumulated file stays where the accumulator
// wrote it, and `maximal.tsv` beside them names the ones currently maximal,
// rewritten after each batch. `maximal-preclimb.tsv` names the members of the
// snapshot the output climb starts from.

#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include "config/filters.hpp"
#include "config/runtime.hpp"
#include "filter/antichain.hpp"
#include "filter/implication.hpp"
#include "fingerprint/lasso.hpp"
#include "genetic/deadline.hpp"
#include "runner/black.hpp"
#include "solver_calls.hpp"
#include "thread_pool.hpp"

// Whether @p cfg streams the implication filter: whenever the filter runs at
// all, since the accumulator always feeds it.
inline bool implication_streams(const FilterConfig& cfg) {
    return cfg.run_implication;
}

// The listing, beside `maximal.tsv`, of the maximal set the output climb
// starts from: the output a run without the climb writes.
inline constexpr const char* k_preclimb_listing = "maximal-preclimb.tsv";

// What the streaming filter asks of a specification, per front end. Every
// solver-backed rule is handed the stream's own checker.
template <typename Spec>
struct MaximalStreamRules {
    // Whether the first implies the second, a timeout reading false, as the
    // batch filter reads one.
    std::function<bool(const Spec&, const Spec&, SatisfiabilityChecker&)>
        implies;
    // Ranks the members of an equivalence class. May be empty.
    std::function<double(const Spec&)> similarity;
    // May be empty, which skips the sampled-word prefilter.
    std::function<std::vector<fingerprint::PackedFingerprint>(
        const std::vector<Spec>&)>
        fingerprints;
};

// How many specifications reached each screen, for the filter report.
struct MaximalStreamCounts {
    std::size_t n_pushed{0};
    std::size_t n_distinct{0};
};

// Whether a new filter zeroes ImplicationFilterStats or adds to them.
enum class MaximalStreamStats : std::uint8_t { Reset, Keep };

template <typename Spec>
class StreamingMaximalFilter {
   public:
    // @p listing_path is where the names of the maximal members go; empty
    // writes no listing. With @p stats at Reset, ImplicationFilterStats from
    // here on count this filter's sweep alone; at Keep, this sweep adds to
    // what they already hold.
    StreamingMaximalFilter(const RuntimeConfig& cfg,
                           MaximalStreamRules<Spec> rules,
                           std::string listing_path,
                           MaximalStreamStats stats = MaximalStreamStats::Reset)
        : m_rules(std::move(rules)), m_listing_path(std::move(listing_path)) {
        assert(m_rules.implies);
        // The batch filters' settings (src/repair/evolution.cpp explains
        // them). Set before the coordinator starts, which is the only other
        // thread to read the checker.
        m_checker.set_timeout(cfg.black_timeout);
        m_checker.set_spot_budget(cfg.black_timeout);
        if (stats == MaximalStreamStats::Reset) {
            antichain::reset_stats();
        }
        // The coordinator's solver calls, and the pool tasks it queues, count
        // against the mechanism that built the filter.
        m_coordinator =
            std::thread([this, mechanism = SolverCallScope::current()] {
                const SolverCallScope scope(mechanism);
                run();
            });
    }

    // A filter destroyed unfinished is being unwound past, so it answers its
    // remaining checks without asking the solver and discards what they say.
    ~StreamingMaximalFilter() {
        m_abandoned.store(true, std::memory_order_relaxed);
        close_and_join();
    }

    StreamingMaximalFilter(const StreamingMaximalFilter&) = delete;
    StreamingMaximalFilter& operator=(const StreamingMaximalFilter&) = delete;
    StreamingMaximalFilter(StreamingMaximalFilter&&) = delete;
    StreamingMaximalFilter& operator=(StreamingMaximalFilter&&) = delete;

    // Queues @p spec for the next batch. @p name is its file under the
    // accumulated directory, or empty for a specification no file holds,
    // which then never appears in the listing. Called from one thread only.
    void push(const Spec& spec, std::string name) {
        assert(!m_finished);
        ++m_counts.n_pushed;
        if (!m_seen.insert(spec).second) {
            return;
        }
        ++m_counts.n_distinct;
        {
            const std::scoped_lock lock(m_mutex);
            m_queue.push_back({spec, std::move(name), m_next_sequence++});
        }
        m_ready.notify_one();
    }

    // Waits for every queued batch to merge and returns the maximal set in
    // the order its members were pushed. Rethrows whatever stopped the
    // coordinator, if anything did.
    std::vector<Spec> finish() {
        assert(!m_finished);
        close_and_join();
        m_finished = true;
        if (m_error) {
            std::rethrow_exception(m_error);
        }
        std::vector<Spec> maximal;
        maximal.reserve(m_members.size());
        for (Member& member : m_members) {
            maximal.push_back(std::move(member.spec));
        }
        return maximal;
    }

    // Waits for every batch queued so far to merge and returns a copy of the
    // maximal set, in push order, leaving the filter open for more pushes.
    // Rethrows whatever stopped the coordinator, if anything did.
    // Where @p listing_name is given and the filter keeps a listing, the
    // names of the members returned are also written to a file of that name
    // beside the listing, which the merges that follow never touch.
    std::vector<Spec> snapshot(const std::string& listing_name = {}) {
        assert(!m_finished);
        std::unique_lock<std::mutex> lock(m_mutex);
        m_idle.wait(lock, [this] { return m_queue.empty() && !m_busy; });
        if (m_error) {
            std::rethrow_exception(m_error);
        }
        // The coordinator is idle and waits for a push, which only this
        // thread makes, so the members hold still while they are written.
        if (!listing_name.empty() && !m_listing_path.empty()) {
            write_listing((std::filesystem::path(m_listing_path).parent_path() /
                           listing_name)
                              .string());
        }
        std::vector<Spec> maximal;
        maximal.reserve(m_members.size());
        for (const Member& member : m_members) {
            maximal.push_back(member.spec);
        }
        return maximal;
    }

    // Complete only once finish() has returned.
    [[nodiscard]] const MaximalStreamCounts& counts() const { return m_counts; }

   private:
    struct Entry {
        Spec spec;
        std::string name;
        std::size_t sequence{0};
    };

    struct Member {
        Spec spec;
        std::string name;
        std::size_t sequence{0};
        double key{0.0};
    };

    void close_and_join() {
        {
            const std::scoped_lock lock(m_mutex);
            m_closing = true;
        }
        m_ready.notify_one();
        if (m_coordinator.joinable()) {
            m_coordinator.join();
        }
    }

    // A pool task must never wait on another pool task, so this runs on a
    // thread of its own rather than as a task: it blocks on the regions it
    // opens, and a worker blocked that way is one the region cannot use.
    void run() {
        for (;;) {
            std::vector<Entry> batch;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_ready.wait(lock,
                             [this] { return !m_queue.empty() || m_closing; });
                if (m_queue.empty()) {
                    return;
                }
                batch.swap(m_queue);
                m_busy = true;
            }
            if (m_abandoned.load(std::memory_order_relaxed)) {
                settle();
                return;
            }
            // After a failure the rest of the queue is drained unread, since
            // finish() is going to throw rather than return a set.
            if (!m_error) {
                // The coordinator's own time and, through the pool, that of
                // every task the merge runs. It ends before settle(), so a
                // snapshot() or finish() that returns has the batch counted.
                const CpuCharge charge(
                    &ImplicationFilterStats::n_stream_cpu_ns);
                try {
                    merge(std::move(batch));
                    write_listing(m_listing_path);
                } catch (...) {
                    m_error = std::current_exception();
                }
            }
            settle();
        }
    }

    // Marks the coordinator idle once a batch is merged, for snapshot().
    void settle() {
        {
            const std::scoped_lock lock(m_mutex);
            m_busy = false;
        }
        m_idle.notify_all();
    }

    bool abandoned() const {
        return m_abandoned.load(std::memory_order_relaxed);
    }

    void merge(std::vector<Entry> batch) {
        for (const Entry& entry : batch) {
            m_any_named = m_any_named || !entry.name.empty();
        }
        std::vector<Spec> incoming;
        incoming.reserve(batch.size());
        for (const Entry& entry : batch) {
            incoming.push_back(entry.spec);
        }
        const std::vector<double> incoming_keys =
            antichain::keys_of(incoming, m_rules.similarity);

        const std::size_t n_settled = m_members.size();
        std::vector<Spec> specs;
        std::vector<double> keys;
        specs.reserve(n_settled + incoming.size());
        keys.reserve(n_settled + incoming.size());
        for (const Member& member : m_members) {
            specs.push_back(member.spec);
            keys.push_back(member.key);
        }
        specs.insert(specs.end(), incoming.begin(), incoming.end());
        keys.insert(keys.end(), incoming_keys.begin(), incoming_keys.end());
        // Drawn over the members and the batch together rather than kept per
        // member: the table's model words are those of the specs it is drawn
        // over, so a member's old fingerprint lacks the batch's. The models
        // and each formula's bit on each word are memoised, so a member costs
        // black one call in all and is evaluated only on the new words.
        // Past the run's end time no check asks the solver, so neither do
        // the fingerprints that would spare one.
        std::vector<fingerprint::PackedFingerprint> prints;
        if (m_rules.fingerprints && !RunDeadline::past_end()) {
            prints = m_rules.fingerprints(specs);
        }

        const std::vector<std::uint8_t> subsumed = antichain::merge_subsumed(
            specs, keys, prints, n_settled,
            [this](const Spec& lhs, const Spec& rhs) {
                if (abandoned()) {
                    return false;
                }
                // Past the run's end time a check reads as not implied, as a
                // timed-out one does: the output keeps a repair it could not
                // prove subsumed rather than wait for the solver.
                if (RunDeadline::past_end()) {
                    DeadlineStats::unchecked_implications.fetch_add(
                        1, std::memory_order_relaxed);
                    return false;
                }
                return m_rules.implies(lhs, rhs, m_checker);
            },
            TaskPriority::Background, {});

        // Members first and then the batch, each in push order, and every
        // batch was pushed after every member: the result stays in push
        // order with no sort.
        std::vector<Member> members;
        for (std::size_t idx = 0; idx < n_settled; ++idx) {
            if (subsumed[idx] == 0U) {
                members.push_back(std::move(m_members[idx]));
            }
        }
        for (std::size_t idx = 0; idx < batch.size(); ++idx) {
            if (subsumed[n_settled + idx] == 0U) {
                assert(members.empty() ||
                       members.back().sequence < batch[idx].sequence);
                members.push_back({std::move(batch[idx].spec),
                                   std::move(batch[idx].name),
                                   batch[idx].sequence, incoming_keys[idx]});
            }
        }
        m_members = std::move(members);
    }

    // Written whole to a temporary file and renamed over the last listing,
    // so a run killed mid-write leaves the previous batch's listing intact
    // rather than half of this one. Nothing is written until a named
    // specification has arrived, which is also what guarantees the
    // accumulator has created the directory.
    void write_listing(const std::string& path) {
        if (path.empty() || m_listing_failed || !m_any_named) {
            return;
        }
        const std::string temporary = path + ".tmp";
        std::ofstream listing(temporary, std::ios::out | std::ios::trunc);
        if (!listing) {
            warn_listing("could not open " + temporary);
            return;
        }
        listing << "file\n";
        for (const Member& member : m_members) {
            if (!member.name.empty()) {
                listing << member.name << "\n";
            }
        }
        listing.close();
        if (!listing) {
            warn_listing("could not write " + temporary);
            return;
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error);
        if (error) {
            warn_listing("could not rename " + temporary + ": " +
                         error.message());
        }
    }

    // Reports once and then stops trying, as the accumulator's own writer
    // does: the listing is a convenience and must never take the run with it.
    void warn_listing(const std::string& message) {
        m_listing_failed = true;
        std::cerr << "warning: " << message
                  << "; the run continues without a maximal listing\n";
    }

    SatisfiabilityChecker m_checker;
    MaximalStreamRules<Spec> m_rules;
    std::string m_listing_path;

    std::mutex m_mutex;
    std::condition_variable m_ready;
    std::vector<Entry> m_queue;
    bool m_closing{false};
    // Set while the coordinator merges a batch it took off the queue.
    bool m_busy{false};
    std::condition_variable m_idle;
    std::atomic<bool> m_abandoned{false};

    // The pushing thread's alone.
    std::unordered_set<Spec> m_seen;
    std::size_t m_next_sequence{0};
    bool m_finished{false};

    // The coordinator's alone until it is joined, except that snapshot()
    // reads them under the mutex while the coordinator is idle.
    std::vector<Member> m_members;
    std::exception_ptr m_error;
    bool m_any_named{false};
    bool m_listing_failed{false};

    // The pushing thread's alone, both fields being counted in push().
    MaximalStreamCounts m_counts;

    // Last, so every member it reads is constructed before it starts.
    std::thread m_coordinator;
};
