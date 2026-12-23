#pragma once

#include "../playback/WaveformSink.h"

#include "CellCanvas.h"
#include "ScopeRefresh.h"
#include "WaveformCurve.h"

#include <cellui/CellSlot.h>
#include <cellui/Charts.h>
#include <cellui/ImageSlot.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// The waveform drawn on the visualization thread and published to its slot, as SpectrumSlotSink does the spectrum:
// the image slot where the display has pictures, else the cell slot. Each picture is of the newest samples. A curve
// no value of which moved by a pixel is not drawn again, and silence is painted once, never before a sound.
class WaveformSlotSink : public WaveformSink {
 public:
  WaveformSlotSink(cellui::ImageSlotWriter writer, cellui::CellSlotWriter cells, std::unique_ptr<cellui::Charts> charts)
    : writer_(std::move(writer)), cells_(std::move(cells)), charts_(std::move(charts)) {}

  // UI thread.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setUpdatePeriod(std::chrono::milliseconds period) { refresh_.setPeriod(period); }
  // Forget what was shown, as when the scopes come back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  bool takesWaveform() const override { return (writer_.open() && writer_.snapshot()->geometry.cell_width > 0) || (charts_ && cells_.open()); }

  // Visualization thread.
  void samples(std::span<const float> mono, int sample_rate) override;

  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }

 private:
  bool ready();
  void draw(int sample_rate);

  cellui::ImageSlotWriter writer_;
  cellui::CellSlotWriter cells_;
  std::unique_ptr<cellui::Charts> charts_;
  CellCanvas canvas_;
  std::atomic<bool> live_{false}, reset_{false};
  std::atomic<uint64_t> drawn_{0};
  ScopeRefresh refresh_;

  // The visualization thread's alone.
  std::vector<float> history_, last_values_;
  waveform_curve::Scale scale_;
  bool on_cells_ = false;  // which slot the last curve went to
  bool blank_ = true, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;
};
