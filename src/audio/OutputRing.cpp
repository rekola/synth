#include "OutputRing.h"

#include <algorithm>
#include <cstring>

using namespace std;

size_t
OutputRing::capacityFor(size_t period_frames, int periods, size_t callback_frames) {
  period_frames = max<size_t>(period_frames, 1);
  const size_t base = period_frames * static_cast<size_t>(max(periods, 2));
  const size_t needed = callback_frames + period_frames;
  const size_t whole_periods = (needed + period_frames - 1) / period_frames * period_frames;
  return max(base, whole_periods);
}

OutputRing::OutputRing(size_t channels, size_t capacity_frames)
  : channels_(max<size_t>(channels, 1)), capacity_(max<size_t>(capacity_frames, 1)), data_(channels_ * capacity_, 0.0f) { }

size_t
OutputRing::queued() const {
  return static_cast<size_t>(written_.load(memory_order_acquire) - read_.load(memory_order_acquire));
}

size_t
OutputRing::write(const float * const * planes, size_t plane_count, size_t frames) {
  const uint64_t w = written_.load(memory_order_relaxed);
  const auto have = static_cast<size_t>(w - read_.load(memory_order_acquire));
  const size_t count = min(frames, capacity_ - have);
  for (size_t c = 0; c < channels_; c++) {
    const float * plane = c < plane_count ? planes[c] : nullptr;
    for (size_t i = 0; i < count; i++) data_[static_cast<size_t>((w + i) % capacity_) * channels_ + c] = plane ? plane[i] : 0.0f;
  }
  if (count > 0) started_.store(true, memory_order_relaxed);
  written_.store(w + count, memory_order_release);
  return count;
}

void
OutputRing::render(float * out, size_t frames) {
  if (frames > largest_request_.load(memory_order_relaxed)) largest_request_.store(frames, memory_order_relaxed);
  const uint64_t r = read_.load(memory_order_relaxed);
  const auto have = static_cast<size_t>(written_.load(memory_order_acquire) - r);
  const size_t count = min(frames, have);
  // At most one wrap: only what was written is read.
  const auto at = static_cast<size_t>(r % capacity_);
  const size_t first = min(count, capacity_ - at);
  memcpy(out, data_.data() + at * channels_, first * channels_ * sizeof(float));
  memcpy(out + first * channels_, data_.data(), (count - first) * channels_ * sizeof(float));
  read_.store(r + count, memory_order_release);
  if (count < frames) {
    memset(out + count * channels_, 0, (frames - count) * channels_ * sizeof(float));
    if (started_.load(memory_order_relaxed)) underruns_.fetch_add(1, memory_order_relaxed);
  }
  if (hook_ && capacity_ - (have - count) >= hook_threshold_) hook_(hook_context_);
}
