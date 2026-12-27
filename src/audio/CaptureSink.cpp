#include "CaptureSink.h"

#include <algorithm>

using namespace std;

CaptureSink::CaptureSink(int device_rate, int song_rate, size_t max_block, size_t ring_frames)
  : device_rate_(device_rate), song_rate_(song_rate), max_block_(max(max_block, size_t{1})), ring_(ring_frames) {
  if (device_rate != song_rate && device_rate > 0 && song_rate > 0) {
    resampler_ = make_unique<dsp::StreamResampler>(device_rate, song_rate, max_block_);
    converted_.assign(resampler_->maxOutputFor(max_block_), 0.0f);
  }
}

void
CaptureSink::feed(void * self, const float * mono, size_t frames) {
  static_cast<CaptureSink *>(self)->put(mono, frames);
}

void
CaptureSink::put(const float * mono, size_t frames) {
  while (frames > 0) {
    const size_t n = min(frames, max_block_);
    if (resampler_) {
      const size_t made = resampler_->process(mono, n, converted_.data());
      ring_.write(converted_.data(), made);
    } else {
      ring_.write(mono, n);
    }
    mono += n;
    frames -= n;
  }
}
