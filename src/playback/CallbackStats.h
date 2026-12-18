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
#include <vector>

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
    double control_max_ms = 0;     // the most control work (events, device changes) done between one write and the next callback
    double write_max_ms = 0;       // the longest hand-over of a block to the device
    double p50_ms = 0, p99_ms = 0, p999_ms = 0; // percentiles of the wall time (to the fine bin's upper edge)
    double max_cpu_ms = 0;         // the longest callback in thread CPU time; a wall time far above it
                                   // is time the thread was not running
    uint64_t xruns = 0;            // as the device backend counts them
    uint64_t heap_allocations = 0; // inside callbacks (operator new calls; counted by util/RtHeapNew.cpp)
    uint64_t heap_frees = 0;
    uint64_t heap_misses = 0;      // of those, ones the real-time heap could not serve (malloc did)
    uint64_t foreign_frees = 0;    // blocks malloc made that the audio thread let go of
    uint64_t capture_reads = 0;    // times the input was read (only while it is wanted)
    double capture_max_ms = 0;     // the longest of those reads, with what is done with the input
    uint64_t capture_overruns = 0; // input the device lost for want of a read, as the backend counts them
    uint64_t late_chunks = 0;      // buffered tracks' chunks a worker had not delivered when the playhead reached them (a hole in the sound)
    uint64_t late_recovered = 0;   // chunks that were so late a block's tail was faded out, but came before their own span
    uint64_t worker_overflows = 0; // times a worker's job queue was full (the audio thread did not wait: the chunk was skipped)
    struct TrackLate {
      int track_id = 0;
      uint64_t holes = 0;
      uint64_t recovered = 0;
    };
    std::vector<TrackLate> late_by_track; // only tracks that were ever late
    uint64_t worker_chunks = 0;
    double worker_render_mean_ms = 0; // a chunk's render, from the job's start to its filing in the FIFO
    double worker_render_max_ms = 0;
    double worker_turnaround_max_ms = 0;   // posted by the audio thread to filed (the wait for a busy worker included)
    double lead_ms = 0;                    // what a chunk has to fit in
    uint64_t worker_over_quarter_lead = 0; // chunks whose turnaround took more than a quarter / half of it
    uint64_t worker_over_half_lead = 0;
    int realtime_tracks = 0; // tracks the callback renders at the playhead now
    int realtime_tracks_max = 0;
    double realtime_mean_ms = 0; // callback time spent rendering them, per callback
    double realtime_max_ms = 0;
  };

  // What the render workers and the realtime set came to, as the audio thread reads it (Player).
  struct RenderReport {
    uint64_t late_chunks = 0, late_recovered = 0, worker_overflows = 0;
    uint64_t worker_chunks = 0;
    int64_t worker_render_total_ns = 0, worker_render_max_ns = 0, worker_turnaround_max_ns = 0;
    uint64_t worker_over_quarter_lead = 0, worker_over_half_lead = 0;
    double lead_ms = 0;
    int realtime_tracks = 0;
    int64_t realtime_total_ns = 0, realtime_max_ns = 0; // callback time on the realtime tracks, summed over callbacks
  };
  static constexpr size_t kMaxLateTracks = 32;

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

  // Audio thread: the totals so far of what the render workers failed to deliver in time,
  // what they cost, and what the realtime tracks cost the callback.
  void setRenderReport(const RenderReport & r) {
    block_.realtime_ns = r.realtime_total_ns - prev_report_.realtime_total_ns;
    block_.realtime_tracks = r.realtime_tracks;
    block_.late_chunks = r.late_chunks - prev_report_.late_chunks;
    block_.worker_overflows = r.worker_overflows - prev_report_.worker_overflows;
    prev_report_ = r;
    late_chunks_.store(r.late_chunks, std::memory_order_relaxed);
    late_recovered_.store(r.late_recovered, std::memory_order_relaxed);
    worker_overflows_.store(r.worker_overflows, std::memory_order_relaxed);
    worker_chunks_.store(r.worker_chunks, std::memory_order_relaxed);
    worker_render_total_ns_.store(r.worker_render_total_ns, std::memory_order_relaxed);
    worker_render_max_ns_.store(r.worker_render_max_ns, std::memory_order_relaxed);
    worker_turnaround_max_ns_.store(r.worker_turnaround_max_ns, std::memory_order_relaxed);
    lead_ms_.store(r.lead_ms, std::memory_order_relaxed);
    worker_over_quarter_lead_.store(r.worker_over_quarter_lead, std::memory_order_relaxed);
    worker_over_half_lead_.store(r.worker_over_half_lead, std::memory_order_relaxed);
    realtime_tracks_.store(r.realtime_tracks, std::memory_order_relaxed);
    if (r.realtime_tracks > realtime_tracks_max_.load(std::memory_order_relaxed)) realtime_tracks_max_.store(r.realtime_tracks, std::memory_order_relaxed);
    realtime_total_ns_.store(r.realtime_total_ns, std::memory_order_relaxed);
    realtime_max_ns_.store(r.realtime_max_ns, std::memory_order_relaxed);
  }
  // Audio thread: one track's lateness (slot < kMaxLateTracks; tracks beyond that are only in the totals).
  void setTrackLateness(size_t slot, int track_id, uint64_t holes, uint64_t recovered) {
    if (slot >= kMaxLateTracks) return;
    late_tracks_[slot].id.store(track_id, std::memory_order_relaxed);
    late_tracks_[slot].holes.store(holes, std::memory_order_relaxed);
    late_tracks_[slot].recovered.store(recovered, std::memory_order_relaxed);
    if (slot >= late_track_count_.load(std::memory_order_relaxed)) late_track_count_.store(slot + 1, std::memory_order_relaxed);
  }

  // The block period; call again if it changes (a new device).
  void setPeriod(double seconds);
  // How much sound the device holds queued when full (its ring buffer), for the xrun diagnosis.
  void setRingTime(double seconds) { ring_ns_ = seconds * 1e9; }

  // Audio thread: around the write of the finished block to the device. The time from one
  // write to the next is what the device's queue has to cover, so an xrun is a gap between
  // writes longer than the queue: before the callback began, or inside it.
  void writeBegin() {
    write_begin_ns_ = toNs(Clock::now());
    block_.render_ns = write_begin_ns_ - start_ns_;
    if (measure_cpu_) block_.render_cpu_ns = threadCpuNs() - start_cpu_ns_;
  }
  void writeEnd() {
    write_end_ns_ = toNs(Clock::now());
    const int64_t spent = write_end_ns_ - write_begin_ns_;
    block_.write_ns = spent;
    if (spent > write_max_ns_.load(std::memory_order_relaxed)) write_max_ns_.store(spent, std::memory_order_relaxed);
  }
  // Audio thread: time the loop spent on control work (events, preparing) since the last callback, which is
  // part of the wait before the next one and not of its own.
  void noteControl(int64_t ns) { control_pending_ns_ += ns; }
  int64_t periodNs() const { return static_cast<int64_t>(period_ns_.load(std::memory_order_relaxed)); }

  // Audio thread, after end(): the device's playback xruns (its count less the input overruns it
  // also counts) rose during this block.
  bool playbackXrunThisBlock() const { return xrun_this_block_; }
  // Audio thread: a line saying where the time went in the block that just xran, or "" when one
  // was said a moment ago (a burst of xruns is one report).
  std::string describeXrun();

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
    block_ = Block{};
    block_.control_ns = control_pending_ns_;
    if (control_pending_ns_ > control_max_ns_.load(std::memory_order_relaxed)) control_max_ns_.store(control_pending_ns_, std::memory_order_relaxed);
    control_pending_ns_ = 0;
    block_.idle_ns = write_end_ns_ ? ns - write_end_ns_ : -1;
    if (measure_cpu_) start_cpu_ns_ = threadCpuNs();
  }
  // `device_xruns` is the device's count (input overruns included), `capture_overruns` those of it.
  void end(uint64_t device_xruns, uint64_t capture_overruns) {
    uint64_t playback = device_xruns > capture_overruns ? device_xruns - capture_overruns : 0;
    xrun_this_block_ = playback > playback_xruns_seen_ && callbacks_.load(std::memory_order_relaxed) > 0;
    playback_xruns_seen_ = playback;
    int64_t spent = toNs(Clock::now()) - start_ns_;
    block_.wall_ns = spent;
    record(spent);
    if (measure_cpu_) {
      int64_t cpu = threadCpuNs() - start_cpu_ns_;
      block_.cpu_ns = cpu;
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
  // What one callback did, for the report of an xrun in it (audio thread only).
  struct Block {
    int64_t idle_ns = -1;         // from the end of the last write to this callback's start (-1: no last write)
    int64_t control_ns = 0;       // of which the loop spent on control work
    int64_t write_ns = 0;         // the hand-over of the block to the device
    int64_t render_ns = 0;        // start to the write
    int64_t render_cpu_ns = 0;    // of which the thread ran on a CPU
    int64_t wall_ns = 0, cpu_ns = 0;
    int64_t realtime_ns = 0;      // of the render, on tracks no worker had rendered ahead
    int realtime_tracks = 0;
    uint64_t late_chunks = 0, worker_overflows = 0; // workers' failures met in this block
  };
  Block block_;
  RenderReport prev_report_;
  int64_t control_pending_ns_ = 0; // audio thread only
  std::atomic<int64_t> control_max_ns_{0}, write_max_ns_{0};
  int64_t write_begin_ns_ = 0, write_end_ns_ = 0, last_diagnosis_ns_ = 0;
  uint64_t playback_xruns_seen_ = 0, xruns_since_diagnosis_ = 0;
  bool xrun_this_block_ = false;
  double ring_ns_ = 0;
  int64_t start_ns_ = 0; // audio thread only
  int64_t capture_start_ns_ = 0; // audio thread only
  std::atomic<uint64_t> capture_reads_{0}, capture_overruns_{0};
  std::atomic<uint64_t> late_chunks_{0}, late_recovered_{0}, worker_overflows_{0}, worker_chunks_{0};
  std::atomic<int64_t> worker_render_total_ns_{0}, worker_render_max_ns_{0}, worker_turnaround_max_ns_{0}, realtime_total_ns_{0}, realtime_max_ns_{0};
  std::atomic<double> lead_ms_{0};
  std::atomic<uint64_t> worker_over_quarter_lead_{0}, worker_over_half_lead_{0};
  std::atomic<int> realtime_tracks_{0}, realtime_tracks_max_{0};
  struct LateSlot {
    std::atomic<int> id{0};
    std::atomic<uint64_t> holes{0}, recovered{0};
  };
  std::array<LateSlot, kMaxLateTracks> late_tracks_;
  std::atomic<size_t> late_track_count_{0};
  std::atomic<int64_t> capture_max_ns_{0};
  std::atomic<int64_t> last_start_ns_{0};
  std::atomic<uint64_t> callbacks_{0};
  std::atomic<int64_t> total_ns_{0}, max_ns_{0}, window_max_ns_{0}, max_gap_ns_{0};
  std::array<std::atomic<uint64_t>, kBuckets> histogram_{};
  std::array<std::atomic<uint64_t>, kFineBins> fine_{};
  std::atomic<int64_t> max_cpu_ns_{0};
  int64_t start_cpu_ns_ = 0; // audio thread only
  bool measure_cpu_ = true; // two system calls a block; what tells computing from being kept waiting
  std::atomic<uint64_t> over_half_{0}, over_period_{0}, late_starts_{0}, xruns_{0};

  std::FILE * file_ = nullptr;
  std::thread reporter_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
};

#endif
