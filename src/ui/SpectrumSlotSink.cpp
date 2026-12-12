#include "SpectrumSlotSink.h"

#include "SpectrumCurve.h"

#include <cellui/TraceImage.h>

#include <algorithm>
#include <chrono>
#include <cmath>

bool SpectrumSlotSink::ready() {
  if (!writer_.wanted() || !live_.load(std::memory_order_acquire)) return false;
  const auto snapshot = writer_.snapshot();
  if (!snapshot->style || snapshot->geometry.empty() || snapshot->geometry.cell_width <= 0) return false;
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    last_fft_.clear();
    last_values_.clear();
    blank_ = true;
    dirty_ = has_drawn_ = false;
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
  const auto snapshot = writer_.snapshot();
  // A new size, colours, a resume or being allowed again: what is shown is not this snapshot's.
  if (has_drawn_ && snapshot->generation != drawn_generation_) dirty_ = true;
  if (!dirty_ || last_fft_.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  if (!rate_.due(now)) return;
  if (!draw(*snapshot)) return;  // refused: still to draw
  dirty_ = false;
  rate_.published(now);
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
