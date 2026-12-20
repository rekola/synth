#include "MeterSlotSink.h"

#include <cellui/SparklineImage.h>

#include <optional>

void MeterSlotSink::levels(const std::vector<float> & rms, const std::string & label) {
  if (!live_.load(std::memory_order_acquire)) return;
  // The UI thread allows one of the two slots; the picture slot when it has pixels to draw in.
  const bool pictures = writer_.accepting();
  const bool cells = !pictures && cells_.accepting();
  if (!pictures && !cells) return;
  const auto snapshot = pictures ? writer_.snapshot() : cells_.snapshot();
  if (!snapshot->style) return;
  if (pictures ? (snapshot->geometry.empty() || snapshot->geometry.cell_width <= 0) : (snapshot->size.rows <= 0 || snapshot->size.cols <= 0)) return;
  if (cells != on_cells_) {
    // The other slot: its picture is not the one shown, and the cells' bars are the displays' own measurements.
    on_cells_ = cells;
    levels_.setDirect(cells);
    last_rms_.clear();
    has_drawn_ = false;
    dirty_ = true;
    drawn_generation_ = 0;
  }
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    levels_.clear();
    last_rms_.clear();
    has_drawn_ = false;
  }
  // A new size, colours, a resume or being allowed again: what is shown is not this snapshot's.
  if (snapshot->generation != drawn_generation_) dirty_ = true;
  auto now = std::chrono::steady_clock::now();
  // A reading equal to the last still goes in while the bars fall.
  if (rms != last_rms_ || !levels_.atRest()) {
    last_rms_ = rms;
    levels_.feed(rms, now);
    dirty_ = true;
  }
  // A meter that has never sounded stays the cells' (blank) until it does.
  if (!has_drawn_ && levels_.atRest()) dirty_ = false;
  if (label != last_label_) {
    last_label_ = label;
    dirty_ = true;
  }
  if (!dirty_ || !(pictures ? writer_.wanted() : cells_.wanted())) return;  // the last picture waits for its frame
  if (!(pictures ? draw(*snapshot, label) : drawCells(*snapshot, label))) return;  // refused: still to draw, and nothing counted as drawn
  dirty_ = false;
  has_drawn_ = true;
  drawn_generation_ = snapshot->generation;
}

bool MeterSlotSink::drawCells(const cellui::WriterSnapshot & snapshot, const std::string & label) {
  const int rows = snapshot.size.rows, cols = snapshot.size.cols;
  if (!cell_plane_ || !cell_buffer_ || cell_style_ != snapshot.style || cell_buffer_->rows() != rows || cell_buffer_->cols() != cols) {
    cell_plane_.reset();
    cell_buffer_ = std::make_unique<cellui::CellBuffer>(rows, cols);
    cell_style_ = snapshot.style;
    cell_plane_ = std::make_unique<cellui::SurfacePlane>(*cell_buffer_, *cell_style_);
  }
  cellui::SurfacePlane & plane = *cell_plane_;
  plane.setBgColor(cell_style_->window_bg_color);
  plane.erase();
  levels_.present();
  auto readings = levels_.readings(static_cast<size_t>(2 * cols));
  cellui::SparklineLook look{cell_style_->window_bg_color, std::nullopt, label};
  cell_charts_->drawSparkline(plane, 0, 0, rows, readings, look, 0, rows, 1);
  plane.refresh();
  if (before_publish_) before_publish_();
  if (!cells_.publish(cellui::scene::CellGrid::make(*cell_buffer_))) return false;
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool MeterSlotSink::draw(const cellui::WriterSnapshot & snapshot, const std::string & label) {
  const cellui::SlotGeometry & geometry = snapshot.geometry;
  const auto & style = snapshot.style;
  const size_t cols = static_cast<size_t>(geometry.width / geometry.cell_width);
  // Two bars to a cell, as many as fit.
  auto readings = levels_.readings(2 * cols);
  std::vector<std::optional<cellui::SparklineReading>> slots(readings.begin(), readings.end());
  if (slots.size() % 2) slots.push_back(std::nullopt);
  const unsigned width = static_cast<unsigned>(slots.size() / 2 * static_cast<size_t>(geometry.cell_width));
  const unsigned height = static_cast<unsigned>(geometry.height);
  cellui::SparklineLook look{style->window_bg_color, std::nullopt, label};
  auto picture = cellui::sparkline_image::renderPicture(slots, look, width, height, *style, static_cast<float>(geometry.scale), geometry.hdr,
                                                        static_cast<float>(geometry.cell_height));
  if (before_publish_) before_publish_();
  if (!writer_.publish(std::move(picture))) return false;
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}
