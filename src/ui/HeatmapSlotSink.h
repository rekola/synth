#pragma once

#include "../playback/DiracSink.h"
#include "SlotRate.h"

#include <cellui/ImageSlot.h>

#include <atomic>
#include <functional>
#include <vector>

// The DirAC heatmap drawn on the visualization thread and published to its image slot, as the meter and the spectrum
// are. It keeps the UI path's brightness reference and skips (a grid no cell of which moved about two colour
// levels, and the empty grid painted once). Each publish is a whole new picture: the grid enlarged to the slot's
// size with the four axis labels over it.
class HeatmapSlotSink : public DiracSink {
 public:
  explicit HeatmapSlotSink(cellui::ImageSlotWriter writer);

  // UI thread.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setMinInterval(std::chrono::nanoseconds gap) { rate_.setMinInterval(gap); }
  // Forget what was shown, as when the scopes come back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  bool takesGrid() const override { return writer_.open() && writer_.snapshot()->geometry.cell_width > 0; }

  // Visualization thread.
  void grid(const std::array<float, DiracAnalyzer::kGridSize> & grid, const std::array<float, DiracAnalyzer::kNumBands> & diffuse_energy) override;
  void flush() override;

  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }
  // What the last publish cost, for the figures: microseconds to make the picture, and its size in bytes.
  uint64_t lastRenderMicros() const { return render_us_.load(std::memory_order_relaxed); }
  uint64_t lastPictureBytes() const { return bytes_.load(std::memory_order_relaxed); }
  bool pendingForTest() const { return dirty_ || (has_drawn_ && writer_.snapshot()->generation != drawn_generation_); }

 private:
  bool ready();
  bool draw(const cellui::WriterSnapshot & snapshot);

  cellui::ImageSlotWriter writer_;
  std::atomic<bool> live_{false}, reset_{false};
  SlotRate rate_;
  std::atomic<uint64_t> drawn_{0}, render_us_{0}, bytes_{0};

  // The visualization thread's alone.
  std::vector<float> brightness_, saturation_;  // what is to be shown
  std::vector<int> last_brightness_, last_saturation_;  // quantised, of what was last accepted
  float running_max_ = 0.0f;
  bool blank_ = true, dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;
};
