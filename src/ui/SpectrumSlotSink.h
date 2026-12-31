#pragma once

#include "../playback/SpectrumSink.h"

#include "CellCanvas.h"
#include "ScopeRefresh.h"

#include <cellui/CellSlot.h>
#include <cellui/Charts.h>
#include <cellui/ImageSlot.h>

#include <atomic>
#include <functional>
#include <memory>

// The spectrum recorded on the visualization thread and published to its image slot, as MeterSlotSink does the meter:
// the same curve LineChart draws (spectrum_curve::values() through the trace painter), from the slot's snapshot.
// Skips what the UI path skips: an unchanged analysis, a curve no value of which moved a pixel, and a silent one
// after the empty curve has been painted once.
class SpectrumSlotSink : public SpectrumSink {
 public:
  // Where the display has no pictures the curve goes to the cell slot instead: the same values drawn with the cell
  // charts on a private plane and published as a grid.
  explicit SpectrumSlotSink(cellui::ImageSlotWriter writer, cellui::CellSlotWriter cells = {}, std::unique_ptr<cellui::Charts> charts = {})
    : writer_(std::move(writer)), cells_(std::move(cells)), charts_(std::move(charts)) {}

  // UI thread.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setUpdatePeriod(std::chrono::milliseconds period) { refresh_.setPeriod(period); }
  // Forget what was shown, as when the scopes come back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  bool takesSpectrum() const override { return (writer_.open() && writer_.snapshot()->geometry.cell_width > 0) || (charts_ && cells_.open()); }

  // Visualization thread.
  void fft(const std::vector<float> & db, float bin_hz) override;
  void flush() override;

  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }
  bool pendingForTest() const { return dirty_ || (has_drawn_ && (on_cells_ ? cells_.snapshot() : writer_.snapshot())->generation != drawn_generation_); }
  void setBeforePublishForTest(std::function<void()> fn) { before_publish_ = std::move(fn); }

 private:
  bool ready();
  bool draw(const cellui::WriterSnapshot & snapshot);
  bool drawCells(const cellui::WriterSnapshot & snapshot);

  cellui::ImageSlotWriter writer_;
  cellui::CellSlotWriter cells_;
  std::unique_ptr<cellui::Charts> charts_;
  CellCanvas canvas_;
  bool on_cells_ = false;  // which slot the last curve went to
  std::atomic<bool> live_{false}, reset_{false};
  std::atomic<uint64_t> drawn_{0};

  // The visualization thread's alone.
  std::vector<float> last_fft_, last_values_;
  float hz_ = 0.0f;
  ScopeRefresh refresh_;
  bool blank_ = true, dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;
  std::function<void()> before_publish_;
};
