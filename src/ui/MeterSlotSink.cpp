#include "MeterSlotSink.h"

#include <cellui/SparklineImage.h>

#include <optional>

void MeterSlotSink::setStyles(const cellui::StyleProvider & styles) {
  auto copy = std::make_shared<const cellui::StyleProvider>(styles);
  std::lock_guard<std::mutex> lock(styles_mutex_);
  styles_ = std::move(copy);
}

std::shared_ptr<const cellui::StyleProvider> MeterSlotSink::styles() const {
  std::lock_guard<std::mutex> lock(styles_mutex_);
  return styles_;
}

void MeterSlotSink::levels(const std::vector<float> & rms, const std::string & label) {
  if (!writer_.wanted() || !live_.load(std::memory_order_acquire)) return;
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    levels_.clear();
    last_rms_.clear();
    has_drawn_ = false;
  }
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
  if (!dirty_ || now - last_publish_ < std::chrono::nanoseconds(min_interval_ns_.load(std::memory_order_acquire))) return;
  dirty_ = false;
  last_publish_ = now;
  draw(label);
  has_drawn_ = true;
}

void MeterSlotSink::draw(const std::string & label) {
  auto geometry = writer_.geometry();
  auto style = styles();
  if (!style || geometry.empty() || geometry.cell_width <= 0) return;
  const size_t cols = static_cast<size_t>(geometry.width / geometry.cell_width);
  // Two bars to a cell, as many as fit.
  auto readings = levels_.readings(2 * cols);
  std::vector<std::optional<cellui::SparklineReading>> slots(readings.begin(), readings.end());
  if (slots.size() % 2) slots.push_back(std::nullopt);
  const unsigned width = static_cast<unsigned>(slots.size() / 2 * static_cast<size_t>(geometry.cell_width));
  const unsigned height = static_cast<unsigned>(geometry.height);
  cellui::SparklineLook look{style->window_bg_color, std::nullopt, label};
  if (writer_.publish(cellui::sparkline_image::renderPicture(slots, look, width, height, *style, static_cast<float>(geometry.scale), geometry.hdr,
                                                              static_cast<float>(geometry.cell_height))))
    drawn_.fetch_add(1, std::memory_order_relaxed);
}
