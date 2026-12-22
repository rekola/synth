#pragma once

#include <atomic>
#include <chrono>
#include <optional>

// Limits painting, not analysis or presentation. The UI can change the
// period; the painter alone owns the last completed update.
class ScopeRefresh {
 public:
  using Clock = std::chrono::steady_clock;
  void setPeriod(std::chrono::milliseconds period) {
    period_ms_.store(period.count(), std::memory_order_relaxed);
  }
  bool due(Clock::time_point now) const {
    return !last_ || now - *last_ >= std::chrono::milliseconds(period_ms_.load(std::memory_order_relaxed));
  }
  void completed(Clock::time_point now) { last_ = now; }
  void reset() { last_.reset(); }

 private:
  std::atomic<std::chrono::milliseconds::rep> period_ms_{0};
  std::optional<Clock::time_point> last_;
};
