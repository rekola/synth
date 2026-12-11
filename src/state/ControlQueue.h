#ifndef _CONTROLQUEUE_H_
#define _CONTROLQUEUE_H_

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <vector>

class InstrumentPool;
class TrackState;

// Calls aimed at a buffered track's state (a live note, a send moved, a stop),
// made by one thread and run by the one that renders the track, at the start
// of its next chunk. One producer, one consumer, no locks: the producer fills
// a slot and publishes it, the consumer runs and empties it.
class ControlQueue {
 public:
  // The track the call is for (the top-level one that owns it) and the pool
  // the chunk renders with.
  using Call = std::function<void(TrackState &, const InstrumentPool *)>;

  explicit ControlQueue(size_t capacity = 2048) : slots_(capacity) {}

  // Producer. False when full (the call is dropped and counted, and the renderer is told
  // to let go of the track's voices, so a lost release cannot leave a note stuck).
  bool post(Call call) {
    auto tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) >= slots_.size()) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      overflowed_.store(true, std::memory_order_release);
      return false;
    }
    slots_[tail % slots_.size()] = std::move(call);
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  // How many calls have been posted so far: what a job made now is to run, no more
  // (a worker behind by a block must not run the calls made for the next one).
  uint64_t posted() const { return tail_.load(std::memory_order_acquire); }

  // Consumer: runs the calls posted so far, or up to `limit` of them (a count from posted()), in order.
  void drain(TrackState & track, const InstrumentPool & pool, uint64_t limit = UINT64_MAX) {
    auto head = head_.load(std::memory_order_relaxed);
    auto tail = std::min<uint64_t>(tail_.load(std::memory_order_acquire), limit);
    for (; head < tail; head++) {
      auto & slot = slots_[head % slots_.size()];
      slot(track, &pool);
      slot = nullptr;
      head_.store(head + 1, std::memory_order_release);
    }
  }

  // Consumer: whether a call was dropped since the last time this was asked.
  bool takeOverflow() { return overflowed_.exchange(false, std::memory_order_acq_rel); }
  // Anyone: a drop that is not a call's (a chunk the worker's queue had no room for).
  void markOverflow() { overflowed_.store(true, std::memory_order_release); }

  size_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

 private:
  std::vector<Call> slots_;
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
  std::atomic<size_t> dropped_{0};
  std::atomic<bool> overflowed_{false};
};

#endif
