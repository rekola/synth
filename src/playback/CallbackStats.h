#ifndef _CALLBACKSTATS_H_
#define _CALLBACKSTATS_H_

#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

// What the audio callback costs against the block period it has to fit in.
// The audio thread only does a few relaxed atomic updates per block (two
// clock reads, no syscall, no allocation, no I/O); everything that formats
// or writes runs on a reporter thread of its own, started only when
// SYNTH_AUDIO_STATS=<file> asks for a log. The numbers are always collected:
// summary() is what the tests and the end-of-run report read.
//
// A callback is the whole of what one wake of the audio thread does for a
// block: rendering it, encoding, handing it to the device. It is measured in
// wall time, not CPU time, so a preemption or a page fault counts - those are
// the cases that cause an xrun.
class CallbackStats {
 public:
  // Duration as a share of the period, upper bounds in percent; the last
  // bucket holds everything beyond the last bound.
  static constexpr std::array<int, 9> kBucketBoundsPercent = {5, 10, 20, 30, 40, 50, 75, 100, 150};
  static constexpr size_t kBuckets = kBucketBoundsPercent.size() + 1;

  // A finer histogram of the duration itself, four bins an octave from 16 us,
  // for percentiles.
  static constexpr size_t kFineBins = 56;
  static constexpr double kFineBase = 16000.0; // ns

  struct Summary {
    uint64_t callbacks = 0;
    double period_ms = 0;
    double mean_ms = 0;
    double max_ms = 0;
    std::array<uint64_t, kBuckets> histogram{};
    uint64_t over_half_period = 0; // callbacks longer than half the period
    uint64_t over_period = 0;      // callbacks longer than the whole period
    uint64_t late_starts = 0;      // a callback began more than 1.5 periods after the last one
    double max_gap_ms = 0;         // the longest wait between two callback starts
    double p50_ms = 0, p99_ms = 0, p999_ms = 0; // percentiles of the wall time (to the fine bin's upper edge)
    double max_cpu_ms = 0;         // the longest callback in thread CPU time (only with the log on); a
                                   // wall time far above it is time the thread was not running
    uint64_t xruns = 0;            // as the device backend counts them
    uint64_t heap_allocations = 0; // inside callbacks (operator new calls; counted by util/RtHeapNew.cpp)
    uint64_t heap_frees = 0;
    uint64_t heap_misses = 0;      // of those, ones the real-time heap could not serve (malloc did)
    uint64_t foreign_frees = 0;    // blocks malloc made that the audio thread let go of
    uint64_t capture_reads = 0;    // times the input was read (only while it is wanted)
    double capture_max_ms = 0;     // the longest of those reads, with what is done with the input
    uint64_t capture_overruns = 0; // input the device lost for want of a read, as the backend counts them
    uint64_t late_chunks = 0;      // buffered tracks' chunks a worker had not delivered when the playhead reached them
    uint64_t worker_overflows = 0; // times a worker's job queue was full (the audio thread had to wait)
  };

  CallbackStats();
  ~CallbackStats();
  CallbackStats(const CallbackStats &) = delete;
  CallbackStats & operator=(const CallbackStats &) = delete;

  // Audio thread: around one read of the input and what is done with it.
  void captureBegin() { capture_start_ns_ = toNs(Clock::now()); }
  void captureEnd(uint64_t device_overruns) {
    int64_t spent = toNs(Clock::now()) - capture_start_ns_;
    capture_reads_.fetch_add(1, std::memory_order_relaxed);
    if (spent > capture_max_ns_.load(std::memory_order_relaxed)) capture_max_ns_.store(spent, std::memory_order_relaxed);
    capture_overruns_.store(device_overruns, std::memory_order_relaxed);
  }

  // Audio thread: the totals so far of what the render workers failed to deliver in time.
  void setRenderLateness(uint64_t late_chunks, uint64_t worker_overflows) {
    late_chunks_.store(late_chunks, std::memory_order_relaxed);
    worker_overflows_.store(worker_overflows, std::memory_order_relaxed);
  }

  // The block period; call again if it changes (a new device).
  void setPeriod(double seconds);

  // Audio thread: around one callback.
  void begin() {
    auto now = Clock::now();
    auto ns = toNs(now);
    auto last = last_start_ns_.load(std::memory_order_relaxed);
    if (last != 0) {
      int64_t gap = ns - last;
      if (gap > max_gap_ns_.load(std::memory_order_relaxed)) max_gap_ns_.store(gap, std::memory_order_relaxed);
      if (static_cast<double>(gap) > 1.5 * period_ns_.load(std::memory_order_relaxed)) late_starts_.fetch_add(1, std::memory_order_relaxed);
    }
    last_start_ns_.store(ns, std::memory_order_relaxed);
    start_ns_ = ns;
    if (measure_cpu_) start_cpu_ns_ = threadCpuNs();
  }
  void end(uint64_t device_xruns) {
    int64_t spent = toNs(Clock::now()) - start_ns_;
    record(spent);
    if (measure_cpu_) {
      int64_t cpu = threadCpuNs() - start_cpu_ns_;
      if (cpu > max_cpu_ns_.load(std::memory_order_relaxed)) max_cpu_ns_.store(cpu, std::memory_order_relaxed);
    }
    xruns_.store(device_xruns, std::memory_order_relaxed);
  }

  // Any thread.
  Summary summary() const;
  // The text a log line or the final report is made of.
  static std::string format(const Summary & s);

  bool logging() const { return file_ != nullptr; }

 private:
  using Clock = std::chrono::steady_clock;
  static int64_t threadCpuNs();
  static int64_t toNs(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count(); }

  void record(int64_t ns) {
    callbacks_.fetch_add(1, std::memory_order_relaxed);
    total_ns_.fetch_add(ns, std::memory_order_relaxed);
    if (ns > max_ns_.load(std::memory_order_relaxed)) max_ns_.store(ns, std::memory_order_relaxed);
    if (ns > window_max_ns_.load(std::memory_order_relaxed)) window_max_ns_.store(ns, std::memory_order_relaxed);
    double period = period_ns_.load(std::memory_order_relaxed);
    double percent = period > 0 ? 100.0 * static_cast<double>(ns) / period : 0;
    size_t bucket = 0;
    while (bucket < kBucketBoundsPercent.size() && percent > kBucketBoundsPercent[bucket]) bucket++;
    histogram_[bucket].fetch_add(1, std::memory_order_relaxed);
    size_t fine = 0;
    if (static_cast<double>(ns) > kFineBase) fine = std::min(kFineBins - 1, static_cast<size_t>(std::ceil(4.0 * std::log2(static_cast<double>(ns) / kFineBase))));
    fine_[fine].fetch_add(1, std::memory_order_relaxed);
    if (percent > 50) over_half_.fetch_add(1, std::memory_order_relaxed);
    if (percent > 100) over_period_.fetch_add(1, std::memory_order_relaxed);
  }

  void reportLoop();

  std::atomic<double> period_ns_{0};
  int64_t start_ns_ = 0; // audio thread only
  int64_t capture_start_ns_ = 0; // audio thread only
  std::atomic<uint64_t> capture_reads_{0}, capture_overruns_{0};
  std::atomic<uint64_t> late_chunks_{0}, worker_overflows_{0};
  std::atomic<int64_t> capture_max_ns_{0};
  std::atomic<int64_t> last_start_ns_{0};
  std::atomic<uint64_t> callbacks_{0};
  std::atomic<int64_t> total_ns_{0}, max_ns_{0}, window_max_ns_{0}, max_gap_ns_{0};
  std::array<std::atomic<uint64_t>, kBuckets> histogram_{};
  std::array<std::atomic<uint64_t>, kFineBins> fine_{};
  std::atomic<int64_t> max_cpu_ns_{0};
  int64_t start_cpu_ns_ = 0; // audio thread only
  bool measure_cpu_ = false;
  std::atomic<uint64_t> over_half_{0}, over_period_{0}, late_starts_{0}, xruns_{0};

  std::FILE * file_ = nullptr;
  std::thread reporter_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
};

#endif
