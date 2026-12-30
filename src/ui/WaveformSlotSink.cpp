#include "WaveformSlotSink.h"

#include "WaveformCurve.h"

#include <cellui/TraceImage.h>

#include <algorithm>
#include <cmath>

bool WaveformSlotSink::ready() {
  if (!live_.load(std::memory_order_acquire)) return false;
  const bool pictures = writer_.accepting();
  const bool cells = !pictures && charts_ && cells_.accepting();
  if (!pictures && !cells) return false;
  const auto snapshot = pictures ? writer_.snapshot() : cells_.snapshot();
  if (!snapshot->style) return false;
  if (pictures ? (snapshot->geometry.empty() || snapshot->geometry.cell_width <= 0) : (snapshot->size.rows <= 0 || snapshot->size.cols <= 0)) return false;
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    history_.clear();
    blank_ = true;
    has_drawn_ = false;
    refresh_.reset();
  }
  if (cells != on_cells_) {
    on_cells_ = cells;
    has_drawn_ = false;
  }
  return true;
}

void WaveformSlotSink::samples(std::span<const float> mono, int sample_rate) {
  if (!ready()) {
    history_.clear();  // what comes after the gap does not join on to what was before it
    return;
  }
  const size_t keep = waveform_curve::historySize(sample_rate);
  if (mono.size() > keep) mono = mono.last(keep);
  if (history_.size() + mono.size() > keep) {
    history_.erase(history_.begin(), history_.end() - static_cast<std::ptrdiff_t>(std::min(history_.size(), keep - mono.size())));
  }
  history_.insert(history_.end(), mono.begin(), mono.end());
  if (history_.size() == keep) draw(sample_rate);
}

void WaveformSlotSink::draw(int sample_rate) {
  const auto snapshot = on_cells_ ? cells_.snapshot() : writer_.snapshot();
  const bool current = has_drawn_ && snapshot->generation == drawn_generation_;
  const bool silent = std::all_of(history_.begin(), history_.end(), [](float v) { return std::fabs(v) < waveform_curve::kSilence; });
  if (silent && blank_ && (current || !has_drawn_)) return;
  const auto now = ScopeRefresh::Clock::now();
  // A new size or style and the first paint never wait for the rate limit.
  if (current && !refresh_.due(now)) return;
  if (!(on_cells_ ? cells_.wanted() : writer_.wanted())) return;  // the last picture waits for its frame

  const cellui::SlotGeometry & geometry = snapshot->geometry;
  const int rows = snapshot->size.rows, cols = snapshot->size.cols;
  const size_t window = waveform_curve::windowSize(sample_rate);
  const auto shown = std::span<const float>(history_).subspan(waveform_curve::triggerPosition(history_, window), window);
  auto values = waveform_curve::values(shown, static_cast<size_t>(on_cells_ ? 2 * cols : geometry.width));

  bool fresh = false;
  cellui::SurfacePlane * plane = on_cells_ ? &canvas_.begin(*snapshot, fresh) : nullptr;
  if (current && values.size() == last_values_.size()) {
    // The box is 2 high in the values' own units (-1 to 1).
    const float steps = 0.5f * static_cast<float>(plane ? charts_->traceSteps(*plane, rows) : geometry.height);
    const bool same = std::equal(values.begin(), values.end(), last_values_.begin(), [&](float a, float b) { return std::fabs(a - b) * steps < 1.0f; });
    if (same) {
      blank_ = silent;
      return;
    }
  }

  // Always at full scale: the height is the level, and what is over (this is before the limiter) lies flat at the edge.
  // Brighter the further the signal swings, either way.
  std::vector<float> light(values.size());
  std::transform(values.begin(), values.end(), light.begin(), [](float v) { return std::min(std::fabs(v), 1.0f); });
  const auto & style = *snapshot->style;
  const auto trace = style.line_high_color.blend(0.2f, cellui::Color(80, 224, 112));
  cellui::TraceLook look{style.window_bg_color, trace, std::nullopt};
  look.range = std::pair<float, float>{-1.0f, 1.0f};
  look.light = light;
  if (plane) {
    charts_->drawTrace(*plane, 0, 0, rows, cols, values, look, 0, rows, 0);
    if (!canvas_.publish(cells_)) return;
  } else {
    auto picture = cellui::trace_image::renderPicture(values, look, static_cast<unsigned>(geometry.width), static_cast<unsigned>(geometry.height),
                                                      static_cast<float>(geometry.scale), geometry.hdr);
    if (!writer_.publish(std::move(picture))) return;
  }
  last_values_ = std::move(values);
  blank_ = silent;
  has_drawn_ = true;
  drawn_generation_ = snapshot->generation;
  refresh_.completed(now);
  drawn_.fetch_add(1, std::memory_order_relaxed);
}
