#include "genetic/deadline.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <mutex>

#include "config/genetic.hpp"

RunDeadline::RunDeadline(const GeneticConfig& cfg, Clock::time_point origin)
    : m_active(cfg.deadline_mode == DeadlineMode::Finish &&
               cfg.max_wall_s != 0),
      m_origin(origin) {
    if (!m_active) {
        return;
    }
    const std::size_t reserve = reserve_s(cfg.max_wall_s, cfg.end_reserve_s);
    const auto seconds = [](double value) {
        return std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<double>(value));
    };
    const auto max_wall = static_cast<double>(cfg.max_wall_s);
    const double stop_s = max_wall - static_cast<double>(reserve);
    const double end_s = max_wall - tail_s(reserve);
    m_stop_at = origin + seconds(stop_s);
    m_end_at = origin + seconds(end_s);
    DeadlineStats::stop_s = stop_s;
    DeadlineStats::end_s = end_s;
    s_current.store(this, std::memory_order_release);
    m_watcher = std::thread([this] { watch(); });
}

RunDeadline::~RunDeadline() {
    if (!m_active) {
        return;
    }
    {
        const std::scoped_lock lock(m_mutex);
        m_closing = true;
    }
    m_wake.notify_all();
    m_watcher.join();
    const RunDeadline* self = this;
    s_current.compare_exchange_strong(self, nullptr);
}

void RunDeadline::watch() {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_wake.wait_until(lock, m_stop_at, [this] { return m_closing; })) {
        return;
    }
    m_stopped_at.store(Clock::now().time_since_epoch().count(),
                       std::memory_order_relaxed);
    m_stop.store(true, std::memory_order_release);
    if (m_wake.wait_until(lock, m_end_at, [this] { return m_closing; })) {
        return;
    }
    m_end.store(true, std::memory_order_release);
}

double RunDeadline::elapsed_s() const {
    return std::chrono::duration<double>(Clock::now() - m_origin).count();
}

double RunDeadline::since_stop_s() const {
    const Clock::rep stopped = m_stopped_at.load(std::memory_order_relaxed);
    if (!stop_reached() || stopped == 0) {
        return 0.0;
    }
    return std::chrono::duration<double>(
               Clock::now() - Clock::time_point(Clock::duration(stopped)))
        .count();
}

std::size_t RunDeadline::reserve_s(std::size_t max_wall_s,
                                   std::size_t end_reserve_s) {
    const std::size_t reserve =
        end_reserve_s != 0 ? end_reserve_s
                           : std::clamp<std::size_t>(max_wall_s / 20, 30, 600);
    return std::min(reserve, max_wall_s / 2);
}

double RunDeadline::tail_s(std::size_t reserve) {
    const double half = static_cast<double>(reserve) / 2.0;
    return std::min(half,
                    std::clamp(static_cast<double>(reserve) / 10.0, 5.0, 60.0));
}
