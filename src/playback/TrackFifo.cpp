#include "TrackFifo.h"

#include <algorithm>

bool TrackFifo::push(int64_t start, AudioBuffer chunk) {
  auto tail = tail_.load(std::memory_order_relaxed);
  if (tail - head_.load(std::memory_order_acquire) >= slots_.size()) return false;
  auto & slot = slots_[tail % slots_.size()];
  slot.start = start;
  slot.gap_before = start != pushed_end_.load(std::memory_order_relaxed);
  slot.chunk = std::move(chunk);
  pushed_end_.store(start + slot.chunk.numberOfFrames(), std::memory_order_release);
  tail_.store(tail + 1, std::memory_order_release);
  return true;
}

int64_t
TrackFifo::contiguousEnd(int64_t position) const {
  auto head = head_.load(std::memory_order_acquire);
  auto tail = tail_.load(std::memory_order_acquire);
  int64_t end = position;
  for (auto i = head; i < tail; i++) {
    auto & slot = slotAt(i);
    auto slot_end = slot.start + slot.chunk.numberOfFrames();
    if (slot_end <= end) continue;
    if (slot.start > end) break;
    end = slot_end;
  }
  return end;
}

AudioBuffer
TrackFifo::read(int64_t position, int frames, const ChannelConfiguration & config, bool * gap) {
  auto head = head_.load(std::memory_order_acquire);
  auto tail = tail_.load(std::memory_order_acquire);
  int64_t span_end = position + frames;

  // Release what ended before the span, so the producer can reuse the slots.
  while (head < tail) {
    auto & slot = slotAt(head);
    if (slot.start + slot.chunk.numberOfFrames() > position) break;
    head++;
  }
  head_.store(head, std::memory_order_release);

  // The shape of the result is the union of what the covering chunks carry.
  bool has_main = false, has_aux_a = false, has_aux_b = false, solo = false;
  for (auto i = head; i < tail; i++) {
    auto & slot = slotAt(i);
    if (slot.start >= span_end) break;
    has_main = has_main || slot.chunk.hasChannel(Channel::Main);
    has_aux_a = has_aux_a || slot.chunk.hasChannel(Channel::AuxA);
    has_aux_b = has_aux_b || slot.chunk.hasChannel(Channel::AuxB);
    solo = solo || slot.chunk.isSolo();
  }
  AudioBuffer out(has_main ? config.numberOfChannels() : 0, has_aux_a, has_aux_b, frames, solo);
  out.zero();

  // Copies the part of each chunk inside the span, remembering where data runs on without a break.
  int64_t covered = position;
  bool missing = false;
  for (auto i = head; i < tail; i++) {
    auto & slot = slotAt(i);
    if (slot.start >= span_end) break;
    auto chunk_end = slot.start + slot.chunk.numberOfFrames();
    auto from = std::max(slot.start, position);
    auto to = std::min(chunk_end, span_end);
    if (to <= from) continue;
    if (from > covered) missing = true;
    covered = std::max(covered, to);
    auto offset_in_chunk = static_cast<int>(from - slot.start);
    auto offset_in_out = static_cast<int>(from - position);
    auto n = static_cast<int>(to - from);
    int regular = std::min(out.regularChannelCount(), slot.chunk.regularChannelCount());
    for (int c = 0; c < regular; c++) {
      std::copy_n(slot.chunk.getChannelData(c) + offset_in_chunk, n, out.getChannelData(c) + offset_in_out);
    }
    for (auto ch : {Channel::AuxA, Channel::AuxB}) {
      if (out.hasChannel(ch) && slot.chunk.hasChannel(ch)) std::copy_n(slot.chunk.getChannel(ch) + offset_in_chunk, n, out.getChannel(ch) + offset_in_out);
    }

    // A fade-in where data starts after a gap (not at the origin or right behind the previous chunk).
    if (slot.gap_before && slot.start >= position && slot.start < span_end) {
      int fade = std::min<int>(kFadeFrames, static_cast<int>(to - slot.start));
      for (int c = 0; c < out.numberOfChannels(); c++) {
        auto * data = out.getChannelData(c) + (slot.start - position);
        for (int k = 0; k < fade; k++) data[k] *= static_cast<float>(k) / static_cast<float>(fade);
      }
    }
  }
  if (covered < span_end) missing = true;

  // A fade-out where data stops inside the span with nothing right behind it.
  if (covered < span_end && covered > position) {
    bool continues = false;
    for (auto i = head; i < tail; i++) {
      if (slotAt(i).start == covered) continues = true;
    }
    if (!continues) {
      int fade = std::min<int>(kFadeFrames, static_cast<int>(covered - position));
      for (int c = 0; c < out.numberOfChannels(); c++) {
        auto * data = out.getChannelData(c) + (covered - position);
        for (int k = 0; k < fade; k++) data[-1 - k] *= static_cast<float>(k + 1) / static_cast<float>(fade + 1);
      }
    }
  }
  if (gap) *gap = missing;
  return out;
}

void TrackFifo::flush(int64_t origin) {
  head_.store(tail_.load(std::memory_order_acquire), std::memory_order_release);
  pushed_end_.store(origin, std::memory_order_release);
}

void TrackFifo::dropFrom(int64_t position) {
  auto head = head_.load(std::memory_order_acquire);
  auto tail = tail_.load(std::memory_order_acquire);
  while (tail > head && slotAt(tail - 1).start >= position) tail--;
  tail_.store(tail, std::memory_order_release);
  // Not the end of what is left, so the next chunk counts as after a gap.
  pushed_end_.store(tail > head ? slotAt(tail - 1).start + slotAt(tail - 1).chunk.numberOfFrames() - 1 : position - 1, std::memory_order_release);
}
