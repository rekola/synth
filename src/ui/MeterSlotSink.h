#pragma once

#include "../playback/MeterSink.h"
#include "ChannelLevels.h"

#include "CellCanvas.h"

#include <cellui/CellSlot.h>
#include <cellui/Charts.h>
#include <cellui/ImageSlot.h>
#include <cellui/SurfacePlane.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>

// The channel meter keeps the bars' smoothing on the visualization thread and publishes an immutable
// Graphics recording to its image slot. The renderer rasterizes it with no hop through the UI thread.
// The UI thread decides whether it is worth publishing (setLive() and the slot's allowed flag); the producer
// publishes once for each frame composed (wanted() is false while the last recording waits).
// On displays without pictures the meter goes to the cell slot instead, using the backend's cell renderer.
// Measurement quality never controls the transport or renderer.
class MeterSlotSink : public MeterSink {
 public:
  explicit MeterSlotSink(cellui::ImageSlotWriter writer, cellui::CellSlotWriter cells = {}, std::unique_ptr<cellui::Charts> charts = {})
    : writer_(std::move(writer)), cells_(std::move(cells)), charts_(std::move(charts)) {}

  // UI thread.
  // The meter is being fed (the link allows it and Arrangement view shows it). Off, what is shown stays as it is.
  void setLive(bool live) { live_.store(live, std::memory_order_release); }
  void setDirect(bool direct) { direct_.store(direct, std::memory_order_release); }
  // Forget the bars, as when the meter comes back after being cleared.
  void reset() { reset_.store(true, std::memory_order_release); }

  // Whether a slot can show the meter: the picture slot on a display with pictures, or the cell slot.
  bool takesMeter() const override { return (writer_.open() && writer_.snapshot()->geometry.cell_width > 0) || (charts_ && cells_.open()); }

  // Visualization thread.
  void levels(const std::vector<float> & rms, const std::string & label, float block_duration_seconds = 0.01f) override;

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
  std::unique_ptr<cellui::Charts> charts_;
  CellCanvas canvas_;  // the private plane the cells are drawn on
  bool on_cells_ = false;  // which slot the last reading went to
  std::atomic<bool> live_{false}, reset_{false}, direct_{false};
  bool direct_applied_ = false;
  std::atomic<uint64_t> drawn_{0};

  // The visualization thread's alone.
  ChannelLevels levels_;
  std::vector<float> last_rms_;
  std::string last_label_;
  bool dirty_ = false, has_drawn_ = false;
  uint64_t drawn_generation_ = 0;  // the snapshot the last published picture was drawn from
  std::function<void()> before_publish_;
};
