#ifndef _TESTS_SF2LAYERSFIXTURE_H_
#define _TESTS_SF2LAYERSFIXTURE_H_

// The multi-region SoundFont the note-off render tests play, so they need no
// installed or downloaded font. All sample data is computed sines.
//
// One preset, "SynthTest Layers" (bank 0, program 0), with three regions that
// every key and velocity starts together. Each has its own frequency, so each
// can be told apart in the mix (all are played at their recorded pitch by key
// 60, velocity envelope at full sustain, release kReleaseSeconds):
//
//  - continuous loop (sampleModes 1) at kContinuousHz: sounds until released.
//  - sustain loop (sampleModes 3) at kSustainLoopHz, with kSustainTailHz data
//    after the loop: the tail is heard only if the release leaves the loop.
//  - no loop (sampleModes 0) at kUnloopedHz, kUnloopedSeconds long: sounds on
//    to the end of its sample unless released.
//
// The periods divide kAnalysisFrames, so a window of that length separates the
// frequencies exactly.

#include "Sf2Fixture.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace sf2fixture {

constexpr int kSampleRate = 44100;
constexpr float kContinuousHz = 441.0f;   // period 100
constexpr float kSustainLoopHz = 882.0f;  // period 50
constexpr float kSustainTailHz = 2205.0f; // period 20
constexpr float kUnloopedHz = 1260.0f;    // period 35
constexpr int kAnalysisFrames = 4200;     // 6 * lcm(100, 50, 20, 35)
constexpr float kReleaseSeconds = 0.2f;
constexpr int kUnloopedSeconds = 5;
constexpr int kRegions = 3;

inline void writeLayersSf2(const std::string & path) {
  std::vector<int16_t> pcm;
  auto sine = [&](float hz, int count) {
    const int period = static_cast<int>(std::lround(static_cast<float>(kSampleRate) / hz));
    for (int i = 0; i < count; i++) {
      pcm.push_back(static_cast<int16_t>(std::lround(0.2 * 32767.0 * std::sin(2.0 * M_PI * (i % period) / period))));
    }
  };
  // SF2 asks for at least 46 zero frames after each sample.
  auto gap = [&]() { pcm.insert(pcm.end(), 46, 0); };
  auto frames = [&]() { return static_cast<uint32_t>(pcm.size()); };

  std::vector<SampleRange> ranges;
  uint32_t start = frames();
  sine(kContinuousHz, 1000);
  ranges.push_back({start, frames(), start + 100, start + 900});
  gap();

  start = frames();
  sine(kSustainLoopHz, 800);
  sine(kSustainTailHz, kSampleRate);
  ranges.push_back({start, frames(), start + 200, start + 800});
  gap();

  start = frames();
  sine(kUnloopedHz, kSampleRate * kUnloopedSeconds);
  ranges.push_back({start, frames(), start, start});
  gap();

  // releaseVolEnv (38, timecents) and sampleModes (54), per region.
  const auto release = static_cast<int16_t>(std::lround(1200.0 * std::log2(static_cast<double>(kReleaseSeconds))));
  PresetSpec preset{"SynthTest Layers", 0, {}, {}};
  preset.region_count = kRegions;
  for (int16_t sample_modes : {1, 3, 0}) preset.region_gens.push_back({GenSpec{38, release}, GenSpec{54, sample_modes}});
  writeMinimalSf2(path, {preset}, pcm, ranges);
}

// Amplitude of the `hz` component of the kAnalysisFrames of `signal` from
// `start`; -1 if the signal is too short, so a short render cannot pass for
// silence.
inline float amplitudeAt(const std::vector<float> & signal, size_t start, float hz) {
  if (start + kAnalysisFrames > signal.size()) return -1.0f;
  double re = 0.0, im = 0.0;
  for (int i = 0; i < kAnalysisFrames; i++) {
    const double phase = 2.0 * 3.14159265358979323846 * hz * i / kSampleRate;
    re += signal[start + static_cast<size_t>(i)] * std::cos(phase);
    im += signal[start + static_cast<size_t>(i)] * std::sin(phase);
  }
  return static_cast<float>(2.0 * std::sqrt(re * re + im * im) / kAnalysisFrames);
}

} // namespace sf2fixture

#endif
