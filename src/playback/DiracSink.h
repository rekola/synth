#pragma once

#include "../dsp/DiracAnalyzer.h"

#include <array>

// Where the visualization thread may hand the DirAC grid to a drawer of its own, as MeterSink does the meter.
// Called on the visualization thread: grid() for every analysis frame, flush() for every audio block.
class DiracSink {
 public:
  virtual ~DiracSink() = default;

  // Whether the sink can draw the heatmap now (it has somewhere to draw).
  virtual bool takesGrid() const = 0;
  virtual void grid(const std::array<float, DiracAnalyzer::kGridSize> & grid, const std::array<float, DiracAnalyzer::kNumBands> & diffuse_energy) = 0;
  // Draws what a rate limit held back.
  virtual void flush() = 0;
};
