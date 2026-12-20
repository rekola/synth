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
// no channels for a silent span), its solo flag and its audio flags (a read
// carries those of every chunk it takes samples from).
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
  // `epoch` is the transport epoch the chunk was rendered in (see cut()).
  bool push(int64_t start, AudioBuffer chunk, uint32_t epoch = 0);

  // Consumer: the samples at [position, position + frames), assembled from the
  // chunks that cover them, silence elsewhere. Chunks wholly before `position`
  // are released. `gap` is set when any of the span had no data. `faded_early` is set
  // when the span had its data but the producer was so late (see setLookahead()) that its
  // tail was faded out: the chunk after it was due before and may still come in time.
  AudioBuffer read(int64_t position, int frames, const ChannelConfiguration & config, bool * gap = nullptr, bool * faded_early = nullptr);

  // Consumer: how many frames beyond a read the producer is expected to have
  // delivered already (the lead less the block). With a lookahead of at least
  // kFadeFrames, a read that ends with fewer than that many frames ready behind
  // it fades its last kFadeFrames out, since the producer is late; the first
  // data after any read that ended in silence fades in. 0 (the default) makes
  // no such judgement, for a producer that fills the FIFO in the same call.
  void setLookahead(int frames) { lookahead_ = frames; }

  // Consumer: the end of the data that runs on without a gap from `position`
  // (`position` itself when there is none).
  int64_t contiguousEnd(int64_t position) const;

  // Producer side: the end of the last chunk pushed (the origin when none).
  int64_t pushedEnd() const { return pushed_end_.load(std::memory_order_acquire); }

  // Consumer: a seek. Chunks of an earlier epoch that begin at or after
  // `position` (what was rendered ahead for the old song position) are ignored
  // from now on, wherever the producer is; chunks that began earlier stay, so
  // the consumer fades out at their end, and the producer's first chunk of
  // `epoch` fades in. The producer learns the epoch from whoever feeds it.
  void cut(int64_t position, uint32_t epoch) {
    cut_position_ = position;
    cut_epoch_ = epoch;
  }

  // Drops everything and starts at `origin`; the first chunk may begin there with no fade-in.
  void flush(int64_t origin);

  // Once the consumer replaces this FIFO, no reader will free its slots.
  void abandon() { abandoned_.store(true, std::memory_order_release); }
  bool abandoned() const { return abandoned_.load(std::memory_order_acquire); }

  size_t capacity() const { return slots_.size(); }
  size_t queued() const { return static_cast<size_t>(tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire)); }

 private:
  struct Slot {
    int64_t start = 0;
    bool gap_before = false; // data did not run on from the chunk before it
    uint32_t epoch = 0;
    AudioBuffer chunk;
  };

  const Slot & slotAt(uint64_t index) const { return slots_[index % slots_.size()]; }
  // Not made for a position the transport has since left.
  bool valid(const Slot & slot) const { return slot.epoch >= cut_epoch_ || slot.start < cut_position_; }

  std::vector<Slot> slots_;
  std::atomic<bool> abandoned_{false};
  std::atomic<uint64_t> head_{0}; // consumer: the first slot still wanted
  std::atomic<uint64_t> tail_{0}; // producer: one past the last published slot
  std::atomic<int64_t> pushed_end_{0};
  uint32_t pushed_epoch_ = 0;        // producer only
  int64_t cut_position_ = INT64_MAX; // consumer only
  uint32_t cut_epoch_ = 0;
  int lookahead_ = 0;         // consumer only
  bool ended_silent_ = false; // consumer only: the last read ended in silence or a fade-out
};

#endif
