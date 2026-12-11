#pragma once

#include "../playback/MeterSink.h"
#include "ChannelLevels.h"

#include <cellui/ImageSlot.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

// The channel meter drawn on the visualization thread: it keeps the bars' smoothing itself, draws the picture with
// its own canvas context and publishes it to the meter's image slot, which the compositor shows with no hop
// through the UI thread. The UI thread decides whether it is worth drawing (setLive(), and the slot's allowed
// flag) and how often (setMinInterval()); where the display has no pictures the slot has no pixels, wanted() is
// false and the UI thread draws the meter in cells as before.
class MeterSlotSink : public MeterSink {
 public:
  explicit MeterSlotSink(cellui::ImageSlotWriter writer) : writer_(std::move(writer)) {}

  // UI thread.
  // The meter is being fed (the link allows it and Arrangement view shows it). Off, what is shown stays as it is.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setMinInterval(std::chrono::nanoseconds gap) { min_interval_ns_.store(gap.count(), std::memory_order_release); }
  // Forget the bars, as when the meter comes back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  // Whether the slot can show the meter: a display with pictures, the slot open.
  bool takesMeter() const override { return writer_.open() && writer_.snapshot()->geometry.cell_width > 0; }

  // Visualization thread.
  void levels(const std::vector<float> & rms, const std::string & label) override;

  // For tests: pictures published, and a call made just before each publish (to close the slot's door in the
  // gap between wanted() and publish() that a real UI thread can hit).
  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }
  // Whether something is still to be drawn: a reading, or a snapshot newer than the last picture's.
  bool pendingForTest() const { return dirty_ || writer_.snapshot()->generation != drawn_generation_; }
  void setBeforePublishForTest(std::function<void()> fn) { before_publish_ = std::move(fn); }

 private:
  // False when the slot refused the picture (paused or closed since wanted()): nothing is then recorded as drawn.
  bool draw(const cellui::WriterSnapshot & snapshot, const std::string & label);

  cellui::ImageSlotWriter writer_;
  std::atomic<bool> live_{false}, reset_{false};
  std::atomic<int64_t> min_interval_ns_{0};
  std::atomic<uint64_t> drawn_{0};

  // The visualization thread's alone.
  ChannelLevels levels_;
  std::vector<float> last_rms_;
  std::string last_label_;
  bool dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;  // the snapshot the last published picture was drawn from
  std::function<void()> before_publish_;
  std::chrono::steady_clock::time_point last_publish_;
};
