#include "CallbackStats.h"

#include "../util/RtAudit.h"
#include "../util/RtHeap.h"
#include "../util/ThreadSupport.h"

#include <fmt/format.h>
#include <cstdlib>
#include <ctime>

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
  s.control_max_ms = static_cast<double>(control_max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.write_max_ms = static_cast<double>(write_max_ns_.load(std::memory_order_relaxed)) / 1e6;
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
  s.late_recovered = late_recovered_.load(std::memory_order_relaxed);
  for (size_t i = 0, n = late_track_count_.load(std::memory_order_relaxed); i < n; i++) {
    auto holes = late_tracks_[i].holes.load(std::memory_order_relaxed), recovered = late_tracks_[i].recovered.load(std::memory_order_relaxed);
    if (holes || recovered) s.late_by_track.push_back({late_tracks_[i].id.load(std::memory_order_relaxed), holes, recovered});
  }
  s.worker_chunks = worker_chunks_.load(std::memory_order_relaxed);
  if (s.worker_chunks) s.worker_render_mean_ms = static_cast<double>(worker_render_total_ns_.load(std::memory_order_relaxed)) / 1e6 / static_cast<double>(s.worker_chunks);
  s.worker_render_max_ms = static_cast<double>(worker_render_max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.worker_turnaround_max_ms = static_cast<double>(worker_turnaround_max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.lead_ms = lead_ms_.load(std::memory_order_relaxed);
  s.worker_over_quarter_lead = worker_over_quarter_lead_.load(std::memory_order_relaxed);
  s.worker_over_half_lead = worker_over_half_lead_.load(std::memory_order_relaxed);
  s.realtime_tracks = realtime_tracks_.load(std::memory_order_relaxed);
  s.realtime_tracks_max = realtime_tracks_max_.load(std::memory_order_relaxed);
  if (s.callbacks) s.realtime_mean_ms = static_cast<double>(realtime_total_ns_.load(std::memory_order_relaxed)) / 1e6 / static_cast<double>(s.callbacks);
  s.realtime_max_ms = static_cast<double>(realtime_max_ns_.load(std::memory_order_relaxed)) / 1e6;
  s.worker_overflows = worker_overflows_.load(std::memory_order_relaxed);
  s.heap_allocations = rt_audit::counters().allocations.load(std::memory_order_relaxed);
  s.heap_frees = rt_audit::counters().frees.load(std::memory_order_relaxed);
  s.heap_misses = rt_audit::counters().misses.load(std::memory_order_relaxed);
  s.foreign_frees = rt_heap::stats().foreign_frees;
  return s;
}

std::string
CallbackStats::describeXrun() {
  const auto now = toNs(Clock::now());
  xruns_since_diagnosis_++;
  if (last_diagnosis_ns_ && now - last_diagnosis_ns_ < 2000000000) return "";
  const auto ms = [](int64_t ns) { return static_cast<double>(ns) / 1e6; };
  const Block & b = block_;
  const double period = period_ns_.load(std::memory_order_relaxed) / 1e6, ring = ring_ns_ / 1e6;
  std::string text = fmt::format("XRUN diagnosis ({} since the last report): ", xruns_since_diagnosis_);
  xruns_since_diagnosis_ = 0;
  last_diagnosis_ns_ = now;
  if (b.idle_ns < 0) return text + "the first block after the stream (re)started, nothing to compare with.";
  const int64_t wake_ns = std::max<int64_t>(0, b.idle_ns - b.control_ns);
  text += fmt::format("{:.1f} ms between writes where the device holds {:.1f} ms (block {:.1f} ms): {:.1f} ms before the callback began ({:.1f} ms of control work, {:.1f} ms of waiting to run), {:.1f} ms inside it ({:.1f} ms handing the block to the device). ",
                      ms(b.idle_ns + b.render_ns), ring, period, ms(b.idle_ns), ms(b.control_ns), ms(wake_ns), ms(b.render_ns), ms(b.write_ns));
  if (b.write_ns > b.render_ns && b.write_ns > b.control_ns && b.write_ns > wake_ns) {
    text += "Cause: the device took long to accept the block (the driver or the audio server), not the song.";
  } else if (b.control_ns > b.render_ns && b.control_ns > wake_ns) {
    text += "Cause: control work (events, preparing a buffer) kept the audio thread from the block.";
  } else if (wake_ns >= b.render_ns) {
    text += "Cause: the audio thread was not running (woke late): scheduling or CPU contention, not the render.";
  } else if (b.render_cpu_ns * 10 >= b.render_ns * 7) {
    text += fmt::format("Cause: rendering too heavy for the audio thread ({:.1f} ms of CPU; {:.1f} ms on {} track(s) rendered on the audio thread itself, the rest mixing, decoding and the send bus).", ms(b.render_cpu_ns),
                        ms(b.realtime_ns), b.realtime_tracks);
  } else {
    text += fmt::format("Cause: the audio thread was held up while rendering: {:.1f} ms wall but {:.1f} ms of CPU, so it was preempted or blocked (other threads or processes using the cores, a lock or a page fault).",
                        ms(b.render_ns), ms(b.render_cpu_ns));
  }
  if (b.late_chunks || b.worker_overflows) text += fmt::format(" Workers this block: {} late chunk(s), {} dropped job(s).", b.late_chunks, b.worker_overflows);
  else text += " Workers were on time this block.";
  return text;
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
  text += fmt::format(" control_max_ms={:.3f} write_max_ms={:.3f}", s.control_max_ms, s.write_max_ms);
  text += fmt::format(" late_chunks={} late_recovered={} worker_overflows={}", s.late_chunks, s.late_recovered, s.worker_overflows);
  if (!s.late_by_track.empty()) {
    text += " late_by_track=[";
    for (size_t i = 0; i < s.late_by_track.size(); i++) text += fmt::format("{}{}:{}/{}", i ? " " : "", s.late_by_track[i].track_id, s.late_by_track[i].holes, s.late_by_track[i].recovered);
    text += "] (track:holes/recovered)";
  }
  if (s.worker_chunks > 0) {
    text += fmt::format(" worker_chunks={} worker_render_mean_ms={:.4f} worker_render_max_ms={:.4f} worker_turnaround_max_ms={:.4f} lead_ms={:.3f} turnaround_over_quarter_lead={} turnaround_over_half_lead={}",
                        s.worker_chunks, s.worker_render_mean_ms, s.worker_render_max_ms, s.worker_turnaround_max_ms, s.lead_ms, s.worker_over_quarter_lead, s.worker_over_half_lead);
  }
  if (s.realtime_tracks_max > 0) {
    text += fmt::format(" realtime_tracks={} realtime_tracks_max={} realtime_mean_ms={:.4f} realtime_max_ms={:.4f}", s.realtime_tracks, s.realtime_tracks_max, s.realtime_mean_ms, s.realtime_max_ms);
  }
  if (s.capture_reads > 0) {
    text += fmt::format(" capture_reads={} capture_max_ms={:.4f} capture_overruns={}", s.capture_reads, s.capture_max_ms, s.capture_overruns);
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
    fmt::print(file_, "blocks={} period_ms={:.3f} max_ms={:.4f} over_half={} over_period={} xruns={} heap_allocs={}\n", s.callbacks - last_callbacks, s.period_ms,
               window_max_ms, s.over_half_period, s.over_period, s.xruns - last_xruns, s.heap_allocations - last_allocs);
    std::fflush(file_);
    last_callbacks = s.callbacks;
    last_xruns = s.xruns;
    last_allocs = s.heap_allocations;
  }
}
