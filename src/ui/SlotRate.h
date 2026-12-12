#pragma once

#include <atomic>
#include <chrono>

// How often a slot's drawer may publish: the UI thread passes a gap and the drawer asks before it draws. The one
// place the three scope sinks (meter, spectrum, heatmap) share, since a slot is to limit itself by what the
// compositor has taken instead of by a rate the UI hands it.
class SlotRate {
 public:
  // UI thread.
  void setMinInterval(std::chrono::nanoseconds gap) { gap_ns_.store(gap.count(), std::memory_order_release); }

  // The drawer's thread.
  bool due(std::chrono::steady_clock::time_point now) const { return now - last_ >= std::chrono::nanoseconds(gap_ns_.load(std::memory_order_acquire)); }
  void published(std::chrono::steady_clock::time_point now) { last_ = now; }

 private:
  std::atomic<int64_t> gap_ns_{0};
  std::chrono::steady_clock::time_point last_;
};
