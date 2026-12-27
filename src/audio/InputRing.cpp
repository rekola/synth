#include "InputRing.h"

#include <algorithm>
#include <cstring>

using namespace std;

InputRing::InputRing(size_t capacity_frames) : capacity_(max<size_t>(capacity_frames, 1)), data_(capacity_, 0.0f) { }

size_t
InputRing::queued() const {
  return static_cast<size_t>(written_.load(memory_order_acquire) - read_.load(memory_order_acquire));
}

size_t
InputRing::write(const float * in, size_t frames) {
  const uint64_t w = written_.load(memory_order_relaxed);
  const auto have = static_cast<size_t>(w - read_.load(memory_order_acquire));
  const size_t count = min(frames, capacity_ - have);
  if (count < frames) {
    overruns_.fetch_add(1, memory_order_relaxed);
    dropped_.fetch_add(frames - count, memory_order_relaxed);
  }
  const auto at = static_cast<size_t>(w % capacity_);
  const size_t first = min(count, capacity_ - at);
  memcpy(data_.data() + at, in, first * sizeof(float));
  memcpy(data_.data(), in + first, (count - first) * sizeof(float));
  written_.store(w + count, memory_order_release);
  if (hook_ && have + count >= hook_threshold_) hook_(hook_context_);
  return count;
}

size_t
InputRing::read(float * out, size_t max_frames) {
  const uint64_t r = read_.load(memory_order_relaxed);
  const auto have = static_cast<size_t>(written_.load(memory_order_acquire) - r);
  const size_t count = min(max_frames, have);
  const auto at = static_cast<size_t>(r % capacity_);
  const size_t first = min(count, capacity_ - at);
  memcpy(out, data_.data() + at, first * sizeof(float));
  memcpy(out + first, data_.data(), (count - first) * sizeof(float));
  read_.store(r + count, memory_order_release);
  return count;
}

void
InputRing::discard() {
  read_.store(written_.load(memory_order_acquire), memory_order_release);
}
