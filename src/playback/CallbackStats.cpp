#include "CallbackStats.h"

#include "../util/RtAudit.h"
#include "../util/RtHeap.h"
#include "../util/ThreadSupport.h"

#include <cstdlib>
#include <ctime>

CallbackStats::CallbackStats() {
  if (const char * path = std::getenv("SYNTH_AUDIO_STATS")) file_ = std::fopen(path, "a");
  measure_cpu_ = file_ != nullptr;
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

int64_t
CallbackStats::threadCpuNs() {
#ifdef _WIN32
  return 0;
#else
  timespec ts;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
#endif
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
  s.max_cpu_ms = static_cast<double>(max_cpu_ns_.load(std::memory_order_relaxed)) / 1e6;
  uint64_t fine[kFineBins];
  uint64_t fine_total = 0;
  for (size_t i = 0; i < kFineBins; i++) fine_total += fine[i] = fine_[i].load(std::memory_order_relaxed);
  auto percentile = [&](double fraction) {
    uint64_t want = static_cast<uint64_t>(std::ceil(fraction * static_cast<double>(fine_total)));
    uint64_t seen = 0;
    for (size_t i = 0; i < kFineBins; i++) {
      seen += fine[i];
      if (seen >= want && fine_total) return kFineBase * std::pow(2.0, static_cast<double>(i) / 4.0) / 1e6;
    }
    return 0.0;
  };
  s.p50_ms = percentile(0.5);
  s.p99_ms = percentile(0.99);
  s.p999_ms = percentile(0.999);
  s.xruns = xruns_.load(std::memory_order_relaxed);
  s.capture_reads = capture_reads_.load(std::memory_order_relaxed);
  s.capture_max_ms = static_cast<double>(capture_max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.capture_overruns = capture_overruns_.load(std::memory_order_relaxed);
  s.late_chunks = late_chunks_.load(std::memory_order_relaxed);
  s.worker_overflows = worker_overflows_.load(std::memory_order_relaxed);
  s.heap_allocations = rt_audit::counters().allocations.load(std::memory_order_relaxed);
  s.heap_frees = rt_audit::counters().frees.load(std::memory_order_relaxed);
  s.heap_misses = rt_audit::counters().misses.load(std::memory_order_relaxed);
  s.foreign_frees = rt_heap::stats().foreign_frees;
  return s;
}

std::string
CallbackStats::format(const Summary & s) {
  char head[1024];
  std::snprintf(head, sizeof(head),
                "callbacks=%llu period_ms=%.3f mean_ms=%.4f p50_ms=%.3f p99_ms=%.3f p99.9_ms=%.3f max_ms=%.4f (%.1f%% of period) max_cpu_ms=%.3f over_half=%llu over_period=%llu late_starts=%llu max_gap_ms=%.3f xruns=%llu heap_allocs=%llu heap_frees=%llu heap_misses=%llu foreign_frees=%llu",
                static_cast<unsigned long long>(s.callbacks), s.period_ms, s.mean_ms, s.p50_ms, s.p99_ms, s.p999_ms, s.max_ms, s.period_ms > 0 ? 100.0 * s.max_ms / s.period_ms : 0.0, s.max_cpu_ms,
                static_cast<unsigned long long>(s.over_half_period), static_cast<unsigned long long>(s.over_period),
                static_cast<unsigned long long>(s.late_starts), s.max_gap_ms, static_cast<unsigned long long>(s.xruns),
                static_cast<unsigned long long>(s.heap_allocations), static_cast<unsigned long long>(s.heap_frees),
                static_cast<unsigned long long>(s.heap_misses), static_cast<unsigned long long>(s.foreign_frees));
  std::string text = head;
  char render[96];
  std::snprintf(render, sizeof(render), " late_chunks=%llu worker_overflows=%llu", static_cast<unsigned long long>(s.late_chunks), static_cast<unsigned long long>(s.worker_overflows));
  text += render;
  if (s.capture_reads > 0) {
    char capture[160];
    std::snprintf(capture, sizeof(capture), " capture_reads=%llu capture_max_ms=%.4f capture_overruns=%llu",
                  static_cast<unsigned long long>(s.capture_reads), s.capture_max_ms, static_cast<unsigned long long>(s.capture_overruns));
    text += capture;
  }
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
