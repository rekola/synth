#include "StreamResampler.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dsp {

namespace {

constexpr double kPi = 3.14159265358979323846;

double sinc(double x) {
  return std::fabs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
}

// Blackman window over [-1, 1].
double window(double x) {
  if (std::fabs(x) >= 1.0) return 0.0;
  return 0.42 + 0.5 * std::cos(kPi * x) + 0.08 * std::cos(2.0 * kPi * x);
}

} // namespace

StreamResampler::StreamResampler(int in_rate, int out_rate, size_t max_block)
  : in_rate_(static_cast<uint64_t>(std::max(in_rate, 1))), out_rate_(static_cast<uint64_t>(std::max(out_rate, 1))),
    step_(static_cast<double>(in_rate_) / static_cast<double>(out_rate_)), max_block_(std::max<size_t>(max_block, 1)) {
  // Below the lower Nyquist rate, with a little room for the transition.
  const double cutoff = (step_ > 1.0 ? 1.0 / step_ : 1.0) * 0.95;
  kernel_.resize(static_cast<size_t>(kPhases + 1) * kTaps);
  for (int phase = 0; phase <= kPhases; phase++) {
    const double frac = static_cast<double>(phase) / kPhases;
    double sum = 0;
    float * row = &kernel_[static_cast<size_t>(phase) * kTaps];
    for (int k = 0; k < kTaps; k++) {
      // Tap k is the input sample at offset k - kHalfTaps + 1 from the one at or
      // before the output's position; its distance from that position:
      const double x = static_cast<double>(k - kHalfTaps + 1) - frac;
      const double h = cutoff * sinc(cutoff * x) * window(x / kHalfTaps);
      row[k] = static_cast<float>(h);
      sum += h;
    }
    // Unity at DC for every phase.
    for (int k = 0; k < kTaps; k++) row[k] = static_cast<float>(row[k] / sum);
  }
  buffer_.assign(max_block_ + static_cast<size_t>(kTaps) + 1, 0.0f);
  reset();
}

void
StreamResampler::reset() {
  std::fill(buffer_.begin(), buffer_.end(), 0.0f);
  // The zeros before the first sample, so the first output is the signal at 0.
  filled_ = kHalfTaps - 1;
  position_ = static_cast<uint64_t>(kHalfTaps - 1) * out_rate_;
}

size_t
StreamResampler::maxOutputFor(size_t in_frames) const {
  return static_cast<size_t>(static_cast<double>(in_frames) / step_) + 2;
}

size_t
StreamResampler::process(const float * in, size_t frames, float * out) {
  frames = std::min(frames, max_block_);
  std::memcpy(buffer_.data() + filled_, in, frames * sizeof(float));
  filled_ += frames;
  size_t produced = 0;
  for (;;) {
    const auto base = static_cast<size_t>(position_ / out_rate_);
    // Taps reach kHalfTaps samples past the base.
    if (base + kHalfTaps >= filled_) break;
    const double at = static_cast<double>(position_ % out_rate_) / static_cast<double>(out_rate_) * kPhases;
    const auto phase = static_cast<size_t>(at);
    const auto blend = static_cast<float>(at - static_cast<double>(phase));
    const float * a = &kernel_[phase * kTaps];
    const float * b = a + kTaps;
    const float * x = buffer_.data() + base - (kHalfTaps - 1);
    float sum = 0;
    for (int k = 0; k < kTaps; k++) sum += x[k] * (a[k] + blend * (b[k] - a[k]));
    out[produced++] = sum;
    position_ += in_rate_;
  }
  // Keep what the next output still reaches back to.
  const auto base = static_cast<size_t>(position_ / out_rate_);
  const size_t keep_from = base >= static_cast<size_t>(kHalfTaps - 1) ? base - (kHalfTaps - 1) : 0;
  if (keep_from > 0) {
    std::memmove(buffer_.data(), buffer_.data() + keep_from, (filled_ - keep_from) * sizeof(float));
    filled_ -= keep_from;
    position_ -= static_cast<uint64_t>(keep_from) * out_rate_;
  }
  return produced;
}

} // namespace dsp
