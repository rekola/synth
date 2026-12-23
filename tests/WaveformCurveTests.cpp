#include "TestFramework.h"

#include "../src/ui/WaveformCurve.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

// A tone with a strong third harmonic, which crosses zero more than once a period, from sample `from` on.
std::vector<float> tone(size_t from, size_t count) {
  std::vector<float> out(count);
  for (size_t i = 0; i < count; i++) {
    const double phase = 2.0 * std::numbers::pi * 220.0 * static_cast<double>(from + i) / 44100.0;
    out[i] = static_cast<float>(0.3 * std::sin(phase) + 0.4 * std::sin(3.0 * phase + 0.7));
  }
  return out;
}

} // namespace

TEST(waveform_of_a_steady_tone_stands_still) {
  const size_t window = waveform_curve::windowSize(44100), history = waveform_curve::historySize(44100);
  std::vector<float> first;
  for (size_t block = 0; block < 50; block++) {
    const auto samples = tone(block * 256, history);
    const size_t at = waveform_curve::triggerPosition(samples, window);
    CHECK(at + window <= samples.size());
    const std::vector<float> shown(samples.begin() + static_cast<long>(at), samples.begin() + static_cast<long>(at + window));
    if (first.empty()) first = shown;
    // Within a sample of the same phase: the crossing lies between two samples.
    for (size_t i = 0; i < window; i++) CHECK_NEAR(shown[i], first[i], 0.06f);
  }
}

TEST(waveform_without_a_crossing_shows_the_newest_window) {
  const std::vector<float> history(100, 0.5f);
  CHECK(waveform_curve::triggerPosition(history, 40) == 60);
}

TEST(waveform_points_keep_a_peak_between_them) {
  std::vector<float> samples(1000, 0.0f);
  samples[437] = 0.8f;
  samples[611] = -0.7f;
  const auto points = waveform_curve::values(samples, 50);
  CHECK(points.size() == 50);
  CHECK_NEAR(*std::max_element(points.begin(), points.end()), 0.8f, 1e-6f);
  CHECK_NEAR(*std::min_element(points.begin(), points.end()), -0.7f, 1e-6f);
}

TEST(waveform_points_are_the_samples_where_those_are_fewer) {
  const std::vector<float> samples{0.1f, 0.2f, 0.3f};
  CHECK(waveform_curve::values(samples, 10) == samples);
}

TEST(waveform_scale_rises_after_a_hold_and_falls_at_once) {
  waveform_curve::Scale scale;
  const std::vector<float> quiet(1000, 0.1f), loud(1000, 0.9f), silence(1000, 0.0f);
  auto feed = [&](const std::vector<float> & block, int times) {
    for (int i = 0; i < times; i++) scale.add(block, 10000);
  };
  feed(quiet, 4);  // less than the hold
  CHECK(scale.gain() == 1.0f);
  feed(quiet, 1);
  CHECK(scale.gain() == 2.0f);
  feed(quiet, 50);
  CHECK(scale.gain() == 8.0f);  // as far as leaves room above the signal
  feed(silence, 50);
  CHECK(scale.gain() == 8.0f);
  feed(loud, 1);
  CHECK(scale.gain() == 1.0f);
  feed(std::vector<float>(1000, 0.001f), 200);
  CHECK(scale.gain() == waveform_curve::Scale::kMaxGain);
}
