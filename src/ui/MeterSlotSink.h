#pragma once

#include "../playback/MeterSink.h"
#include "ChannelLevels.h"

#include <cellui/CellSlot.h>
#include <cellui/Charts.h>
#include <cellui/ImageSlot.h>
#include <cellui/SurfacePlane.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

// The channel meter drawn on the visualization thread: it keeps the bars' smoothing itself, draws the picture with
// its own canvas context and publishes it to the meter's image slot, which the compositor shows with no hop
// through the UI thread. The UI thread decides whether it is worth drawing (setLive(), and the slot's allowed
// flag); it draws once for each frame composed (wanted() is false while the last picture waits); where the display has no pictures the slot has no pixels, wanted() is
// false and the meter goes to the cell slot instead: the same thread draws the bars in cells (the cell charts,
// on a private plane) and publishes the grid, so a display with no pictures, or a quality that asks for cell
// meters, gets the meter with no hop through the UI thread either.
class MeterSlotSink : public MeterSink {
 public:
  explicit MeterSlotSink(cellui::ImageSlotWriter writer, cellui::CellSlotWriter cells = {}, bool sextants = false, bool octants = false)
    : writer_(std::move(writer)), cells_(std::move(cells)), cell_charts_(cellui::cellCharts(sextants, octants)) {}

  // UI thread.
  // The meter is being fed (the link allows it and Arrangement view shows it). Off, what is shown stays as it is.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  // Forget the bars, as when the meter comes back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  // Whether a slot can show the meter: the picture slot on a display with pictures, or the cell slot.
  bool takesMeter() const override { return (writer_.open() && writer_.snapshot()->geometry.cell_width > 0) || cells_.open(); }

  // Visualization thread.
  void levels(const std::vector<float> & rms, const std::string & label) override;

  // For tests: pictures published, and a call made just before each publish (to close the slot's door in the
  // gap between wanted() and publish() that a real UI thread can hit).
  uint64_t drawn() const { return drawn_.load(std::memory_order_relaxed); }
  void setBeforePublishForTest(std::function<void()> fn) { before_publish_ = std::move(fn); }

 private:
  // False when the slot refused the picture (paused or closed since wanted()): nothing is then recorded as drawn.
  bool draw(const cellui::WriterSnapshot & snapshot, const std::string & label);

  // The cell version, for when the picture slot is not the one allowed. False when refused, like draw().
  bool drawCells(const cellui::WriterSnapshot & snapshot, const std::string & label);

  cellui::ImageSlotWriter writer_;
  cellui::CellSlotWriter cells_;
  std::unique_ptr<cellui::Charts> cell_charts_;
  // The private plane the cells are drawn on: made again for a new size or style, never part of the application's tree.
  std::unique_ptr<cellui::CellBuffer> cell_buffer_;
  std::shared_ptr<const cellui::StyleProvider> cell_style_;
  std::unique_ptr<cellui::SurfacePlane> cell_plane_;
  bool on_cells_ = false;  // which slot the last reading went to
  std::atomic<bool> live_{false}, reset_{false};
  std::atomic<uint64_t> drawn_{0};

  // The visualization thread's alone.
  ChannelLevels levels_;
  std::vector<float> last_rms_;
  std::string last_label_;
  bool dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;  // the snapshot the last published picture was drawn from
  std::function<void()> before_publish_;
};
