#pragma once

#include "../playback/SpectrumSink.h"
#include "SlotRate.h"

#include <cellui/ImageSlot.h>

#include <atomic>
#include <functional>

// The spectrum drawn on the visualization thread and published to its image slot, as MeterSlotSink does the meter:
// the same curve LineChart draws (spectrum_curve::values() through the trace painter), from the slot's snapshot.
// Skips what the UI path skips: an unchanged analysis, a curve no value of which moved a pixel, and a silent one
// after the empty curve has been painted once.
class SpectrumSlotSink : public SpectrumSink {
 public:
  explicit SpectrumSlotSink(cellui::ImageSlotWriter writer) : writer_(std::move(writer)) {}

  // UI thread.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setMinInterval(std::chrono::nanoseconds gap) { rate_.setMinInterval(gap); }
  // Forget what was shown, as when the scopes come back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  bool takesSpectrum() const override { return writer_.open() && writer_.snapshot()->geometry.cell_width > 0; }

  // Visualization thread.
  void fft(const std::vector<float> & db, float bin_hz) override;
  void flush() override;

  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }
  bool pendingForTest() const { return dirty_ || (has_drawn_ && writer_.snapshot()->generation != drawn_generation_); }
  void setBeforePublishForTest(std::function<void()> fn) { before_publish_ = std::move(fn); }

 private:
  bool ready();
  bool draw(const cellui::WriterSnapshot & snapshot);

  cellui::ImageSlotWriter writer_;
  std::atomic<bool> live_{false}, reset_{false};
  SlotRate rate_;
  std::atomic<uint64_t> drawn_{0};

  // The visualization thread's alone.
  std::vector<float> last_fft_, last_values_;
  float hz_ = 0.0f;
  bool blank_ = true, dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;
  std::function<void()> before_publish_;
};
