#ifndef _OUTPUTRING_H_
#define _OUTPUTRING_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// Joins the pull model of AudioAPI (a block written when there is room for
// one) to a device that calls back for as many frames as it likes: one thread
// writes whole frames, the device's thread reads whatever it is asked for. The
// reading side never allocates, locks or waits, and zero-fills what is not
// there (an underrun, counted once the first block has been written, so the
// silence before it is the start).
class OutputRing {
 public:
  // Frames the ring must hold: the period times periods, and more only where
  // one callback of `callback_frames` plus the block the writer keeps ahead of
  // it would not fit, in whole periods. A ring this size gives the device
  // what it asks for in steady state without lengthening the latency the
  // periods ask for.
  static size_t capacityFor(size_t period_frames, int periods, size_t callback_frames);

  OutputRing(size_t channels, size_t capacity_frames);

  size_t channels() const { return channels_; }
  size_t capacity() const { return capacity_; }
  // Frames written and not yet taken.
  size_t queued() const;
  size_t room() const { return capacity_ - queued(); }

  // Writing side. Interleaves planar channels; a null plane is silence.
  // Returns the frames taken, fewer than `frames` only where there is no room.
  size_t write(const float * const * planes, size_t plane_count, size_t frames);

  // Reading side, on the device's thread: fills `frames` interleaved frames.
  void render(float * out, size_t frames);

  // Called on the device's thread after a render once `threshold` frames of
  // room are free, to wake the writer. Set before the device starts.
  void setRoomHook(void (*hook)(void *), void * context, size_t threshold) {
    hook_ = hook;
    hook_context_ = context;
    hook_threshold_ = threshold;
  }

  // Callbacks that found less queued than they asked for.
  uint64_t underruns() const { return underruns_.load(std::memory_order_relaxed); }
  // The most frames one callback has asked for.
  size_t largestRequest() const { return largest_request_.load(std::memory_order_relaxed); }

 private:
  size_t channels_, capacity_;
  std::vector<float> data_;
  // Counted since the start; only their difference is used.
  std::atomic<uint64_t> written_{0}, read_{0};
  std::atomic<uint64_t> underruns_{0};
  std::atomic<size_t> largest_request_{0};
  std::atomic<bool> started_{false};
  void (*hook_)(void *) = nullptr;
  void * hook_context_ = nullptr;
  size_t hook_threshold_ = 0;
};

#endif
