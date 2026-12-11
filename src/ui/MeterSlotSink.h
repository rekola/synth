#pragma once

#include "../playback/MeterSink.h"
#include "ChannelLevels.h"

#include <cellui/ImageSlot.h>
#include <cellui/StyleProvider.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>

// The channel meter drawn on the visualization thread: it keeps the bars' smoothing itself, draws the picture with
// its own canvas context and publishes it to the meter's image slot, which the compositor shows with no hop
// through the UI thread. The UI thread decides whether it is worth drawing (setLive(), and the slot's allowed
// flag) and how often (setMinInterval()); where the display has no pictures the slot has no pixels, wanted() is
// false and the UI thread draws the meter in cells as before.
class MeterSlotSink : public MeterSink {
 public:
  explicit MeterSlotSink(cellui::ImageSlotWriter writer) : writer_(std::move(writer)) {}

  // UI thread.
  void setStyles(const cellui::StyleProvider & styles);
  // The meter is being fed (the link allows it and Arrangement view shows it). Off, what is shown stays as it is.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setMinInterval(std::chrono::nanoseconds gap) { min_interval_ns_.store(gap.count(), std::memory_order_release); }
  // Forget the bars, as when the meter comes back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  // Whether the slot can show the meter: a display with pictures, the slot open.
  bool takesMeter() const override { return writer_.open() && writer_.geometry().cell_width > 0; }

  // Visualization thread.
  void levels(const std::vector<float> & rms, const std::string & label) override;

  // For tests: pictures published.
  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }

 private:
  std::shared_ptr<const cellui::StyleProvider> styles() const;
  void draw(const std::string & label);

  cellui::ImageSlotWriter writer_;
  std::atomic<bool> live_{false}, reset_{false};
  std::atomic<int64_t> min_interval_ns_{0};
  std::atomic<uint64_t> drawn_{0};
  mutable std::mutex styles_mutex_;
  std::shared_ptr<const cellui::StyleProvider> styles_;

  // The visualization thread's alone.
  ChannelLevels levels_;
  std::vector<float> last_rms_;
  std::string last_label_;
  bool dirty_ = false, has_drawn_ = false;
  std::chrono::steady_clock::time_point last_publish_;
};
