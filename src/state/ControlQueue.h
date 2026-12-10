#ifndef _CONTROLQUEUE_H_
#define _CONTROLQUEUE_H_

#include <atomic>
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

  explicit ControlQueue(size_t capacity = 256) : slots_(capacity) {}

  // Producer. False when full (the call is dropped and counted).
  bool post(Call call) {
    auto tail = tail_.load(std::memory_order_relaxed);
    if (tail - head_.load(std::memory_order_acquire) >= slots_.size()) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    slots_[tail % slots_.size()] = std::move(call);
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  // Consumer: runs everything posted so far, in order.
  void drain(TrackState & track, const InstrumentPool & pool) {
    auto head = head_.load(std::memory_order_relaxed);
    auto tail = tail_.load(std::memory_order_acquire);
    for (; head < tail; head++) {
      auto & slot = slots_[head % slots_.size()];
      slot(track, &pool);
      slot = nullptr;
      head_.store(head + 1, std::memory_order_release);
    }
  }

  size_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

 private:
  std::vector<Call> slots_;
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
  std::atomic<size_t> dropped_{0};
};

#endif
