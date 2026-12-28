#ifndef _CURVESPEC_H_
#define _CURVESPEC_H_

#include "ParameterDescriptor.h"
#include "SongSource.h"

#include <array>
#include <memory>
#include <span>
#include <vector>

// One routing as playback follows it: the source itself, and how far it goes.
struct CurveTerm {
  SourceSettings source;
  float depth = 0.0f;
  bool two_sided = false;

  bool operator==(const CurveTerm &) const = default;
};

// Everything that moves one parameter, added up. The compiler builds the
// terms off the audio thread; playback shares the immutable list rather than
// allocating or copying it on every routing change.
class CurveSpec {
 public:
  void add(const CurveTerm & term) {
    if (!terms_) terms_ = std::make_shared<std::vector<CurveTerm>>();
    else if (terms_.use_count() != 1) terms_ = std::make_shared<std::vector<CurveTerm>>(*terms_);
    terms_->push_back(term);
  }
  std::span<const CurveTerm> terms() const {
    return terms_ ? std::span<const CurveTerm>(*terms_) : std::span<const CurveTerm>{};
  }
  bool empty() const { return !terms_; }
  bool operator==(const CurveSpec & other) const {
    return terms_ == other.terms_ || (terms_ && other.terms_ && *terms_ == *other.terms_);
  }

 private:
  std::shared_ptr<std::vector<CurveTerm>> terms_;
};

// A voice's parameters that move, each with a curve of its own.
constexpr int kVoiceCurves = 5;
constexpr int voiceCurveOf(ModulationTarget target) { return static_cast<int>(target) - 1; }
constexpr ModulationTarget voiceCurveTarget(int curve) { return static_cast<ModulationTarget>(curve + 1); }

struct TrackCurves {
  std::array<CurveSpec, kVoiceCurves> voice;
  // How far full pressure moves each, in the parameter's offset unit.
  std::array<float, kVoiceCurves> pressure{};
  // The terms that count from each note's start, so each voice has its own.
  std::array<CurveSpec, kVoiceCurves> note;

  bool perVoice(size_t curve) const { return pressure[curve] != 0.0f || !note[curve].empty(); }
};

// The filter around a track, and the track whose position its curve follows.
struct AroundCurve {
  int track_id = -1;
  CurveSpec spec;
};

#endif
