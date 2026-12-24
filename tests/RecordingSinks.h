#pragma once

#include "../src/playback/DiracSink.h"
#include "../src/playback/MeterSink.h"
#include "../src/playback/SpectrumSink.h"
#include "../src/playback/WaveformSink.h"

// What the visualization thread handed to its sinks, kept for a test to read.
struct RecordingSinks : MeterSink, SpectrumSink, DiracSink, WaveformSink {
  bool takesMeter() const override { return true; }
  bool takesSpectrum() const override { return true; }
  bool takesGrid() const override { return true; }
  void levels(const std::vector<float> & rms, const std::string & text) override {
    last_levels = rms;
    label = text;
    level_calls++;
  }
  void fft(const std::vector<float> & db, float) override {
    last_fft = db;
    fft_calls++;
  }
  void grid(const std::array<float, DiracAnalyzer::kGridSize> & g, const std::array<float, DiracAnalyzer::kNumBands> &) override {
    last_grid.assign(g.begin(), g.end());
    grid_calls++;
  }
  bool takesWaveform() const override { return true; }
  void samples(std::span<const float> mono, int) override { last_samples.assign(mono.begin(), mono.end()); }
  void flush() override {}

  std::vector<float> last_levels, last_fft, last_grid, last_samples;
  std::string label;
  int level_calls = 0, fft_calls = 0, grid_calls = 0;
};
