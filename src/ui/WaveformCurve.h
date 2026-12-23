#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

// The live signal as a curve for a trace: a short window of samples, begun at a rising zero crossing so that a
// steady tone stands still from one picture to the next.
namespace waveform_curve {

constexpr float kWindowSeconds = 0.020f;
// How far back a crossing is looked for: a whole period of 50 Hz.
constexpr float kSearchSeconds = 0.020f;
// A signal no sample of which reaches this (-80 dBFS) is shown as silence.
constexpr float kSilence = 1e-4f;

inline size_t windowSize(int sample_rate) { return static_cast<size_t>(kWindowSeconds * static_cast<float>(sample_rate)); }
inline size_t historySize(int sample_rate) { return windowSize(sample_rate) + static_cast<size_t>(kSearchSeconds * static_cast<float>(sample_rate)); }

// Where the window of `window` samples starts in `history`: the rising zero crossing that leads into the largest
// positive lobe. A tone with overtones crosses zero several times a period, and taking any of them would make the
// picture jump. With no crossing, the newest window.
inline size_t triggerPosition(std::span<const float> history, size_t window) {
  if (history.size() <= window) return 0;
  const size_t last = history.size() - window;
  size_t best = last;
  float best_area = 0.0f;
  for (size_t i = 1; i <= last; i++) {
    if (history[i - 1] > 0.0f || history[i] <= 0.0f) continue;
    float area = 0.0f;
    size_t end = i;
    for (; end < history.size() && history[end] > 0.0f; end++) area += history[end];
    // Clearly larger, so that of the equal lobes of a steady tone rounding does not choose.
    if (area > best_area * 1.001f) {
      best_area = area;
      best = i;
    }
    i = std::max(i, end - 1);
  }
  return best;
}

// `samples` as at most `points` values for a trace. Where the samples are denser than the points, a pair of points
// whose stretch has a peak inside it shows that stretch's lowest and highest sample in the order they came, so no
// peak falls between two points; any other stretch is sampled evenly.
inline std::vector<float> values(std::span<const float> samples, size_t points) {
  if (points < 2 || samples.size() <= points) return {samples.begin(), samples.end()};
  std::vector<float> out;
  const size_t pairs = points / 2;
  out.reserve(2 * pairs);
  for (size_t p = 0; p < pairs; p++) {
    const size_t begin = p * samples.size() / pairs, end = (p + 1) * samples.size() / pairs;
    const auto stretch = samples.subspan(begin, end - begin);
    const auto [lo, hi] = std::minmax_element(stretch.begin(), stretch.end());
    const auto first = std::min(lo, hi), second = std::max(lo, hi);
    if (first == stretch.begin() && second == stretch.end() - 1) {
      out.push_back(stretch.front());
      out.push_back(stretch[stretch.size() / 2]);
    } else {
      out.push_back(*first);
      out.push_back(*second);
    }
  }
  return out;
}

// How much the curve is enlarged, in steps of two: a mix is seldom near full scale, and at full scale its shape
// would be a flat line a few rows high. Too large a signal lowers it at once; it rises only once the signal has
// been small for a while, so a beat does not change the scale.
class Scale {
 public:
  static constexpr float kMaxGain = 16.0f;
  static constexpr float kHoldSeconds = 0.5f;

  float gain() const { return gain_; }

  void add(std::span<const float> block, int sample_rate) {
    float peak = 0.0f;
    for (float v : block) peak = std::max(peak, std::fabs(v));
    if (peak < kSilence) return;
    while (gain_ > 1.0f && peak * gain_ > 1.0f) gain_ *= 0.5f;
    // The next step would leave little room above the signal.
    small_for_ = 2.0f * gain_ * peak > 0.8f ? 0 : small_for_ + block.size();
    if (gain_ < kMaxGain && static_cast<float>(small_for_) >= kHoldSeconds * static_cast<float>(sample_rate)) {
      gain_ *= 2.0f;
      small_for_ = 0;
    }
  }

 private:
  float gain_ = 1.0f;
  size_t small_for_ = 0;  // samples
};

} // namespace waveform_curve
