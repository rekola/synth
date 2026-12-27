#ifndef _DSP_STREAMRESAMPLER_H_
#define _DSP_STREAMRESAMPLER_H_

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

// A mono sample-rate converter for a signal that arrives in blocks of any size
// up to a bound: windowed-sinc, the cutoff below the lower of the two Nyquist
// rates so a signal brought down in rate does not alias, one table of kernel
// phases made at construction. process() allocates nothing and takes no lock,
// so it may run on an audio thread. Output sample m is the signal at time
// m / out_rate from the first input sample (zeros before it), so the result
// does not depend on how the input was cut into blocks.
class StreamResampler {
 public:
  static constexpr int kHalfTaps = 16;

  StreamResampler(int in_rate, int out_rate, size_t max_block);

  // Most output frames process() makes from `in_frames` (at most max_block).
  size_t maxOutputFor(size_t in_frames) const;

  // Converts `frames` (at most max_block) input frames; returns the number of
  // output frames written, at most maxOutputFor(frames).
  size_t process(const float * in, size_t frames, float * out);

  void reset();

 private:
  static constexpr int kPhases = 1024;
  static constexpr int kTaps = 2 * kHalfTaps;

  // The position of the next output, in input samples, is position_ / out_rate_:
  // whole numbers, so it never drifts and no cut of the input changes it.
  uint64_t in_rate_, out_rate_;
  double step_; // input samples per output sample
  size_t max_block_;
  std::vector<float> kernel_; // (kPhases + 1) rows of kTaps
  std::vector<float> buffer_;
  size_t filled_ = 0;
  uint64_t position_ = 0; // in buffer_, in 1 / out_rate_ of an input sample
};

} // namespace dsp

#endif
