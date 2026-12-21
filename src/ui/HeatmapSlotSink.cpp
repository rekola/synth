#include "HeatmapSlotSink.h"

#include <cellui/HeatmapChart.h>
#include <cellui/HeatmapImage.h>

#include <chrono>
#include <cmath>

HeatmapSlotSink::HeatmapSlotSink(cellui::ImageSlotWriter writer, cellui::CellSlotWriter cells, std::unique_ptr<cellui::Charts> charts)
  : writer_(std::move(writer)), cells_(std::move(cells)), charts_(std::move(charts)) {}

bool HeatmapSlotSink::ready() {
  if (!live_.load(std::memory_order_acquire)) return false;
  // The picture slot where it is allowed and has pixels, else the cell slot.
  const bool pictures = writer_.accepting();
  const bool cells = !pictures && charts_ && cells_.accepting();
  if (!pictures && !cells) return false;
  const auto snapshot = pictures ? writer_.snapshot() : cells_.snapshot();
  if (!snapshot->style) return false;
  if (pictures ? (snapshot->geometry.empty() || snapshot->geometry.cell_width <= 0) : (snapshot->size.rows <= 0 || snapshot->size.cols <= 0)) return false;
  if (reset_.exchange(false, std::memory_order_acq_rel)) {
    brightness_.clear();
    saturation_.clear();
    last_brightness_.clear();
    last_saturation_.clear();
    running_max_ = 0.0f;
    blank_ = true;
    dirty_ = has_drawn_ = false;
    refresh_.reset();
  }
  if (cells != on_cells_) {
    // The other slot shows nothing yet: what is held is drawn on it at once.
    on_cells_ = cells;
    has_drawn_ = false;
    dirty_ = !brightness_.empty();
  }
  return true;
}

void HeatmapSlotSink::grid(const std::array<float, DiracAnalyzer::kGridSize> & grid, const std::array<float, DiracAnalyzer::kNumBands> & diffuse_energy) {
  if (!ready()) return;
  // The grid's own directional energy plus the per-band diffuse haze spread over every cell.
  float diffuse_sum = 0.0f;
  for (auto e : diffuse_energy) diffuse_sum += e;
  const float local_diffuse = diffuse_sum / static_cast<float>(DiracAnalyzer::kGridSize);
  std::array<float, DiracAnalyzer::kGridSize> displayed;
  float frame_max = 0.0f;
  for (size_t i = 0; i < DiracAnalyzer::kGridSize; i++) {
    displayed[i] = grid[i] + local_diffuse;
    if (displayed[i] > frame_max) frame_max = displayed[i];
  }

  if (frame_max < DiracAnalyzer::kDisplayFloor) {
    // No direction to show: the empty grid, painted once and then left alone.
    running_max_ = 0.0f;
    if (!blank_) {
      blank_ = true;
      last_brightness_.clear();
      last_saturation_.clear();
      brightness_.assign(DiracAnalyzer::kGridSize, 0.0f);
      saturation_.assign(DiracAnalyzer::kGridSize, 0.0f);
      dirty_ = true;
    }
  } else {
    blank_ = false;
    // The brightness reference jumps up on a new peak and decays slowly (about 2 s at the analysis rate).
    if (frame_max > running_max_) running_max_ = frame_max;
    else running_max_ += (frame_max - running_max_) * 0.0058f;
    // log1p of the ratio to the reference, so a decayed cell reads as gone whatever the level was.
    constexpr float kRatioCompression = 16.0f;
    const float log_max = log1pf(kRatioCompression);
    std::vector<float> brightness(DiracAnalyzer::kGridSize), saturation(DiracAnalyzer::kGridSize);
    for (size_t i = 0; i < DiracAnalyzer::kGridSize; i++) {
      const float ratio = running_max_ > 0.0f ? displayed[i] / running_max_ : 0.0f;
      brightness[i] = std::min(1.0f, log1pf(kRatioCompression * ratio) / log_max);
      saturation[i] = displayed[i] > 1e-12f ? grid[i] / displayed[i] : 0.0f;
    }
    // Compared at 1/512 and taken only when a cell has moved by 4 of those from what is shown.
    auto quantize = [](const std::vector<float> & v) {
      std::vector<int> q(v.size());
      for (size_t i = 0; i < v.size(); i++) q[i] = static_cast<int>(v[i] * 512.0f + 0.5f);
      return q;
    };
    auto quantized_brightness = quantize(brightness), quantized_saturation = quantize(saturation);
    auto moved = [](const std::vector<int> & a, const std::vector<int> & b) {
      if (a.size() != b.size()) return true;
      for (size_t i = 0; i < a.size(); i++)
        if (std::abs(a[i] - b[i]) >= 4) return true;
      return false;
    };
    if (moved(quantized_brightness, last_brightness_) || moved(quantized_saturation, last_saturation_)) {
      last_brightness_ = std::move(quantized_brightness);
      last_saturation_ = std::move(quantized_saturation);
      brightness_ = std::move(brightness);
      saturation_ = std::move(saturation);
      dirty_ = true;
    }
  }
  flush();
}

void HeatmapSlotSink::flush() {
  if (!ready()) return;
  const auto snapshot = on_cells_ ? cells_.snapshot() : writer_.snapshot();
  // A new size, colours, a resume or being allowed again: what is shown is not this snapshot's.
  if (has_drawn_ && snapshot->generation != drawn_generation_) dirty_ = true;
  if (!dirty_ || brightness_.empty()) return;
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

bool HeatmapSlotSink::draw(const cellui::WriterSnapshot & snapshot) {
  const cellui::SlotGeometry & geometry = snapshot.geometry;
  const std::vector<cellui::HeatmapChart::Label> labels = {
      {0.5f, 1.0f, "+90", 0.5f, 1.0f},
      {0.5f, 0.0f, "-90", 0.5f, 0.0f},
      {0.0f, 0.5f, "-180", 0.0f, 0.5f},
      {1.0f, 0.5f, "+180", 1.0f, 0.5f},
  };
  const auto start = std::chrono::steady_clock::now();
  auto picture = cellui::heatmap_image::renderPicture(brightness_, saturation_, DiracAnalyzer::kAzimuthBins, DiracAnalyzer::kElevationBins, {}, labels,
                                                      static_cast<unsigned>(geometry.width), static_cast<unsigned>(geometry.height), *snapshot.style,
                                                      static_cast<float>(geometry.cell_height) * 0.6f, geometry.hdr);
  const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
  const uint64_t bytes = picture.hdr.size() * sizeof(float) + picture.pixels.size() * sizeof(uint32_t);
  if (!writer_.publish(std::move(picture))) return false;
  render_us_.store(static_cast<uint64_t>(micros), std::memory_order_relaxed);
  bytes_.store(bytes, std::memory_order_relaxed);
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool HeatmapSlotSink::drawCells(const cellui::WriterSnapshot & snapshot) {
  bool fresh = false;
  cellui::SurfacePlane & plane = canvas_.begin(snapshot, fresh);
  if (fresh) {
    auto chart = charts_->heatmap(plane, DiracAnalyzer::kAzimuthBins, DiracAnalyzer::kElevationBins);
    chart->setLabels({
        {0.5f, 1.0f, "+90", 0.5f, 1.0f},
        {0.5f, 0.0f, "-90", 0.5f, 0.0f},
        {0.0f, 0.5f, "-180", 0.0f, 0.5f},
        {1.0f, 0.5f, "+180", 1.0f, 0.5f},
    });
    heatmap_ = chart.get();
    canvas_.attach(std::move(chart));
  }
  heatmap_->setGrid(brightness_, saturation_);
  heatmap_->commit();
  if (!canvas_.publish(cells_)) return false;
  drawn_.fetch_add(1, std::memory_order_relaxed);
  return true;
}
