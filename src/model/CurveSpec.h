#ifndef _CURVESPEC_H_
#define _CURVESPEC_H_

#include "ParameterDescriptor.h"
#include "SongSource.h"

#include <array>

// One routing as playback follows it: the source itself, and how far it goes.
struct CurveTerm {
  SourceSettings source;
  float depth = 0.0f;
  bool two_sided = false;

  bool operator==(const CurveTerm &) const = default;
};

// Everything that moves one parameter, added up. Of a fixed size, so the audio
// thread can copy it; routings past it are left out.
struct CurveSpec {
  static constexpr int kMaxTerms = 16;
  std::array<CurveTerm, kMaxTerms> terms{};
  int count = 0;

  void add(const CurveTerm & term) {
    if (count < kMaxTerms) terms[static_cast<size_t>(count++)] = term;
  }
  bool operator==(const CurveSpec &) const = default;
};

// A voice's parameters that move, each with a curve of its own.
constexpr int kVoiceCurves = 5;
constexpr int voiceCurveOf(ModulationTarget target) { return static_cast<int>(target) - 1; }
constexpr ModulationTarget voiceCurveTarget(int curve) { return static_cast<ModulationTarget>(curve + 1); }

struct TrackCurves {
  std::array<CurveSpec, kVoiceCurves> voice;
  // How far full pressure moves each, in the parameter's offset unit.
  std::array<float, kVoiceCurves> pressure{};
};

// The filter around a track, and the track whose position its curve follows.
struct AroundCurve {
  int track_id = -1;
  CurveSpec spec;
};

#endif
