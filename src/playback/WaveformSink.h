#pragma once

#include <span>

// Where the visualization thread may hand the signal itself to a drawer of its own, as SpectrumSink does the
// spectrum. Called on the visualization thread for every audio block, silent ones included (as zeros).
class WaveformSink {
 public:
  virtual ~WaveformSink() = default;

  // Whether the sink can draw the waveform now (it has somewhere to draw).
  virtual bool takesWaveform() const = 0;
  virtual void samples(std::span<const float> mono, int sample_rate) = 0;
};
