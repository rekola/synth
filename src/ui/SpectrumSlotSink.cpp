#include "SpectrumSlotSink.h"

#include "SpectrumCurve.h"

#include <cellui/TraceImage.h>

#include <algorithm>
#include <chrono>
#include <cmath>

bool SpectrumSlotSink::ready() {
  if (!live_.load(std::memory_order_acquire)) return false;
  // The picture slot where it is allowed and has pixels, else the cell slot.
  const bool pictures = writer_.accepting();
  const bool cells = !pictures && charts_ && cells_.accepting();
  if (!pictures && !cells) return false;
  const auto snapshot = pictures ? writer_.snapshot() : cells_.snapshot();
  if (!snapshot->style) return false;
  if (pictures ? (snapshot->geometry.empty() || snapshot->geometry.cell_width <= 0) : (snapshot->size.rows <= 0 || snapshot->size.cols <= 0)) return false;
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    last_fft_.clear();
    last_values_.clear();
    blank_ = true;
    dirty_ = has_drawn_ = false;
    refresh_.reset();
  }
  if (cells != on_cells_) {
    // The other slot shows nothing yet: the last analysis is drawn on it at once.
    on_cells_ = cells;
    last_values_.clear();
    has_drawn_ = false;
    dirty_ = !last_fft_.empty();
  }
  return true;
}

void SpectrumSlotSink::fft(const std::vector<float> & db, float bin_hz) {
  if (!ready()) return;
  if (!db.empty() && db != last_fft_) {
    last_fft_ = db;
    hz_ = bin_hz;
    // Everything under the curve's range draws as an empty curve: painted once, then left alone.
    const bool silent = *std::max_element(db.begin(), db.end()) < -spectrum_curve::kRangeDb;
    if (!silent || !blank_) dirty_ = true;
    blank_ = silent;
  }
  flush();
}

void SpectrumSlotSink::flush() {
  if (!ready()) return;
  const auto snapshot = on_cells_ ? cells_.snapshot() : writer_.snapshot();
  // A new size, colours, a resume or being allowed again: what is shown is not this snapshot's.
  if (has_drawn_ && snapshot->generation != drawn_generation_) dirty_ = true;
  if (!dirty_ || last_fft_.empty()) return;
  const auto now = ScopeRefresh::Clock::now();
  // Size/style changes and the first paint after resume never wait for the rate limit.
  if (has_drawn_ && snapshot->generation == drawn_generation_ && !refresh_.due(now)) return;
  if (!(on_cells_ ? cells_.wanted() : writer_.wanted())) return;  // the last picture waits for its frame
  if (!(on_cells_ ? drawCells(*snapshot) : draw(*snapshot))) return;  // refused: still to draw
  refresh_.completed(now);
  dirty_ = false;
  has_drawn_ = true;
  drawn_generation_ = snapshot->generation;
}

bool SpectrumSlotSink::draw(const cellui::WriterSnapshot & snapshot) {
  const cellui::SlotGeometry & geometry = snapshot.geometry;
  const auto & style = snapshot.style;
  const size_t cols = static_cast<size_t>(geometry.width / geometry.cell_width);
  auto values = spectrum_curve::values(last_fft_, hz_, std::max<size_t>(2 * cols, 8));
  if (values.empty()) return true;  // nothing to show (counted as handled)
  // No value moved by a pixel from the picture on show: it would be the same.
  if (has_drawn_ && snapshot.generation == drawn_generation_ && values.size() == last_values_.size()) {
    bool same = true;
    for (size_t i = 0; same && i < values.size(); i++) same = std::fabs(values[i] - last_values_[i]) * static_cast<float>(geometry.height) < 1.0f;
    if (same) return true;
  }
  cellui::TraceLook look{style->window_bg_color, style->line_high_color, style->line_high_color};
  look.range = std::pair<float, float>{0.0f, 1.0f};
  look.light_from = cellui::LightFrom::HEIGHT;
  auto picture = cellui::trace_image::renderPicture(values, look, static_cast<unsigned>(geometry.width), static_cast<unsigned>(geometry.height),
                                                    static_cast<float>(geometry.scale), geometry.hdr);
  if (before_publish_) before_publish_();
  if (!writer_.publish(std::move(picture))) return false;
  last_values_ = std::move(values);
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool SpectrumSlotSink::drawCells(const cellui::WriterSnapshot & snapshot) {
  const int rows = snapshot.size.rows, cols = snapshot.size.cols;
  auto values = spectrum_curve::values(last_fft_, hz_, std::max<size_t>(static_cast<size_t>(2 * cols), 8));
  if (values.empty()) return true;
  bool fresh = false;
  cellui::SurfacePlane & plane = canvas_.begin(snapshot, fresh);
  const float steps = static_cast<float>(charts_->traceSteps(plane, rows));
  // Skip changes below the renderer's resolution.
  if (has_drawn_ && snapshot.generation == drawn_generation_ && values.size() == last_values_.size()) {
    bool same = true;
    for (size_t i = 0; same && i < values.size(); i++) same = std::fabs(values[i] - last_values_[i]) * steps < 1.0f;
    if (same) return true;
  }
  cellui::TraceLook look{canvas_.style().window_bg_color, canvas_.style().line_high_color, canvas_.style().line_high_color};
  look.range = std::pair<float, float>{0.0f, 1.0f};
  look.light_from = cellui::LightFrom::HEIGHT;
  charts_->drawTrace(plane, 0, 0, rows, cols, values, look, 0, rows, 0);
  if (before_publish_) before_publish_();
  if (!canvas_.publish(cells_)) return false;
  last_values_ = std::move(values);
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}
