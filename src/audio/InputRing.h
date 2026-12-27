#ifndef _INPUTRING_H_
#define _INPUTRING_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// The other way round from OutputRing: the device's thread writes whatever
// frames it has captured (mono), the audio thread reads them in the blocks it
// likes. The writing side never allocates, locks or waits; input that does not
// fit is dropped whole-frame and counted, since the writer cannot move the
// reader's place.
class InputRing {
 public:
  explicit InputRing(size_t capacity_frames);

  size_t capacity() const { return capacity_; }
  size_t queued() const;

  // Called on the device's thread once `threshold` frames or more are queued
  // after a write, to wake the reader. Set before the device starts.
  void setDataHook(void (*hook)(void *), void * context, size_t threshold) {
    hook_ = hook;
    hook_context_ = context;
    hook_threshold_ = threshold;
  }

  // Writing side: returns the frames kept.
  size_t write(const float * in, size_t frames);

  // Reading side: up to `max_frames` into `out`; returns how many.
  size_t read(float * out, size_t max_frames);
  // Throws away what is queued (the writer is not running, or what it adds
  // meanwhile is the start of the next take).
  void discard();

  // Writes that lost frames, and the frames lost.
  uint64_t overruns() const { return overruns_.load(std::memory_order_relaxed); }
  uint64_t droppedFrames() const { return dropped_.load(std::memory_order_relaxed); }

 private:
  size_t capacity_;
  std::vector<float> data_;
  std::atomic<uint64_t> written_{0}, read_{0};
  std::atomic<uint64_t> overruns_{0}, dropped_{0};
  void (*hook_)(void *) = nullptr;
  void * hook_context_ = nullptr;
  size_t hook_threshold_ = 0;
};

#endif
