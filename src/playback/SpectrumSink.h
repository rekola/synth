#pragma once

#include <vector>

// Where the visualization thread may hand the spectrum to a drawer of its own, as MeterSink does the meter.
// Called on the visualization thread: flush() for every audio block, fft() for each new analysis (dBFS per linear
// bin `bin_hz` apart).
class SpectrumSink {
 public:
  virtual ~SpectrumSink() = default;

  // Whether the sink can draw the spectrum now (it has somewhere to draw).
  virtual bool takesSpectrum() const = 0;
  virtual void fft(const std::vector<float> & db, float bin_hz) = 0;
  // Draws what a rate limit held back.
  virtual void flush() = 0;
};
