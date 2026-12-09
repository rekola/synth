#ifndef _TRACKFIFO_H_
#define _TRACKFIFO_H_

#include "../audio/AudioBuffer.h"

#include <atomic>
#include <cstdint>
#include <vector>

// Chunks of one track rendered ahead of the playhead, addressed by absolute
// sample position: a producer (a render worker) pushes chunks in order, a
// consumer (the audio callback) reads any [position, position + frames) span.
// A span with no data is silence, with a short fade where data starts or stops
// beside it, and the position still advances, so a late producer costs a gap,
// never drift. A chunk keeps the shape its track made (Main and AuxA/AuxB, or
// no channels for a silent span) and its solo flag.
//
// One producer and one consumer, no locks: the producer fills a slot and then
// publishes it, the consumer reads published slots in place and releases them
// by moving past them. flush() is for when the producer is idle.
class TrackFifo {
 public:
  static constexpr int kFadeFrames = 64;

  explicit TrackFifo(size_t capacity_chunks = 32) : slots_(capacity_chunks) {}

  // Producer: appends a chunk starting at `start`, which must not precede the
  // end of the last one. False when every slot is full.
  bool push(int64_t start, AudioBuffer chunk);

  // Consumer: the samples at [position, position + frames), assembled from the
  // chunks that cover them, silence elsewhere. Chunks wholly before `position`
  // are released. `gap` is set when any of the span had no data.
  AudioBuffer read(int64_t position, int frames, const ChannelConfiguration & config, bool * gap = nullptr);

  // Consumer: the end of the data that runs on without a gap from `position`
  // (`position` itself when there is none).
  int64_t contiguousEnd(int64_t position) const;

  // Producer side: the end of the last chunk pushed (the origin when none).
  int64_t pushedEnd() const { return pushed_end_.load(std::memory_order_acquire); }

  // Producer, with the consumer idle: drops the chunks starting at or after
  // `position` (a seek: what was rendered ahead for the old song position). A
  // chunk beginning earlier stays, so the consumer fades out at its end, and
  // the next push fades in.
  void dropFrom(int64_t position);

  // Drops everything and starts at `origin`; the first chunk may begin there with no fade-in.
  void flush(int64_t origin);

  size_t capacity() const { return slots_.size(); }
  size_t queued() const { return static_cast<size_t>(tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire)); }

 private:
  struct Slot {
    int64_t start = 0;
    bool gap_before = false; // data did not run on from the chunk before it
    AudioBuffer chunk;
  };

  const Slot & slotAt(uint64_t index) const { return slots_[index % slots_.size()]; }

  std::vector<Slot> slots_;
  std::atomic<uint64_t> head_{0}; // consumer: the first slot still wanted
  std::atomic<uint64_t> tail_{0}; // producer: one past the last published slot
  std::atomic<int64_t> pushed_end_{0};
};

#endif
