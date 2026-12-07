#include "CallbackStats.h"

#include "../util/RtAudit.h"
#include "../util/ThreadSupport.h"

#include <cstdlib>

CallbackStats::CallbackStats() {
  if (const char * path = std::getenv("SYNTH_AUDIO_STATS")) file_ = std::fopen(path, "a");
  if (file_) reporter_ = std::thread([this] { reportLoop(); });
}

CallbackStats::~CallbackStats() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (reporter_.joinable()) reporter_.join();
  if (file_) {
    std::fprintf(file_, "final %s\n", format(summary()).c_str());
    std::fclose(file_);
  }
}

void
CallbackStats::setPeriod(double seconds) {
  period_ns_.store(seconds * 1e9, std::memory_order_relaxed);
}

CallbackStats::Summary
CallbackStats::summary() const {
  Summary s;
  s.callbacks = callbacks_.load(std::memory_order_relaxed);
  s.period_ms = period_ns_.load(std::memory_order_relaxed) / 1e6;
  s.max_ms = static_cast<double>(max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.mean_ms = s.callbacks ? static_cast<double>(total_ns_.load(std::memory_order_relaxed)) / 1e6 / static_cast<double>(s.callbacks) : 0;
  for (size_t i = 0; i < kBuckets; i++) s.histogram[i] = histogram_[i].load(std::memory_order_relaxed);
  s.over_half_period = over_half_.load(std::memory_order_relaxed);
  s.over_period = over_period_.load(std::memory_order_relaxed);
  s.late_starts = late_starts_.load(std::memory_order_relaxed);
  s.max_gap_ms = static_cast<double>(max_gap_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.xruns = xruns_.load(std::memory_order_relaxed);
  s.heap_allocations = rt_audit::counters().allocations.load(std::memory_order_relaxed);
  s.heap_frees = rt_audit::counters().frees.load(std::memory_order_relaxed);
  return s;
}

std::string
CallbackStats::format(const Summary & s) {
  char head[512];
  std::snprintf(head, sizeof(head),
                "callbacks=%llu period_ms=%.3f mean_ms=%.4f max_ms=%.4f (%.1f%% of period) over_half=%llu over_period=%llu late_starts=%llu max_gap_ms=%.3f xruns=%llu heap_allocs=%llu heap_frees=%llu",
                static_cast<unsigned long long>(s.callbacks), s.period_ms, s.mean_ms, s.max_ms, s.period_ms > 0 ? 100.0 * s.max_ms / s.period_ms : 0.0,
                static_cast<unsigned long long>(s.over_half_period), static_cast<unsigned long long>(s.over_period),
                static_cast<unsigned long long>(s.late_starts), s.max_gap_ms, static_cast<unsigned long long>(s.xruns),
                static_cast<unsigned long long>(s.heap_allocations), static_cast<unsigned long long>(s.heap_frees));
  std::string text = head;
  text += " hist[%period]:";
  char item[64];
  for (size_t i = 0; i < kBuckets; i++) {
    if (i < kBucketBoundsPercent.size()) std::snprintf(item, sizeof(item), " <=%d:%llu", kBucketBoundsPercent[i], static_cast<unsigned long long>(s.histogram[i]));
    else std::snprintf(item, sizeof(item), " >%d:%llu", kBucketBoundsPercent.back(), static_cast<unsigned long long>(s.histogram[i]));
    text += item;
  }
  return text;
}

void
CallbackStats::reportLoop() {
  setCurrentThreadName("synth-stats");
  std::unique_lock<std::mutex> lock(mutex_);
  uint64_t last_callbacks = 0, last_xruns = 0, last_allocs = 0;
  while (!stop_) {
    wake_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; });
    auto s = summary();
    double window_max_ms = static_cast<double>(window_max_ns_.exchange(0, std::memory_order_relaxed)) / 1e6;
    std::fprintf(file_, "blocks=%llu period_ms=%.3f max_ms=%.4f over_half=%llu over_period=%llu xruns=%llu heap_allocs=%llu\n",
                 static_cast<unsigned long long>(s.callbacks - last_callbacks), s.period_ms, window_max_ms,
                 static_cast<unsigned long long>(s.over_half_period), static_cast<unsigned long long>(s.over_period),
                 static_cast<unsigned long long>(s.xruns - last_xruns), static_cast<unsigned long long>(s.heap_allocations - last_allocs));
    std::fflush(file_);
    last_callbacks = s.callbacks;
    last_xruns = s.xruns;
    last_allocs = s.heap_allocations;
  }
}
