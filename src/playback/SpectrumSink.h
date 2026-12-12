#pragma once

#include <vector>

// Where the visualization thread may hand the spectrum to a drawer of its own, as MeterSink does the meter.
// Called on the visualization thread: flush() for every audio block, fft() for each new analysis (dBFS per linear
// bin `bin_hz` apart).
class SpectrumSink {
 public:
  virtual ~SpectrumSink() = default;

  // Whether the sink takes the spectrum on from the UI thread's result events (then those leave it alone).
  virtual bool takesSpectrum() const = 0;
  virtual void fft(const std::vector<float> & db, float bin_hz) = 0;
  // Draws what a rate limit held back.
  virtual void flush() = 0;
};
