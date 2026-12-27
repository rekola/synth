#ifndef _CAPTURESINK_H_
#define _CAPTURESINK_H_

#include "InputRing.h"
#include "../dsp/StreamResampler.h"

#include <cstddef>
#include <memory>
#include <vector>

// Where a device's thread puts what it captured: converted to the song's rate
// when the device's differs, then queued for the audio thread. feed() takes no
// lock and allocates nothing; whatever does not fit is dropped and counted.
class CaptureSink {
 public:
  // `max_block` is the most frames one feed() brings (larger ones are cut).
  CaptureSink(int device_rate, int song_rate, size_t max_block, size_t ring_frames);

  InputRing & ring() { return ring_; }
  const InputRing & ring() const { return ring_; }
  bool converts() const { return static_cast<bool>(resampler_); }
  int deviceRate() const { return device_rate_; }
  int songRate() const { return song_rate_; }

  // For the device's callback; `self` is a CaptureSink.
  static void feed(void * self, const float * mono, size_t frames);

 private:
  void put(const float * mono, size_t frames);

  int device_rate_, song_rate_;
  size_t max_block_;
  InputRing ring_;
  std::unique_ptr<dsp::StreamResampler> resampler_;
  std::vector<float> converted_;
};

#endif
