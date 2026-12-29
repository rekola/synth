#ifndef _JUSTINTONATION_H_
#define _JUSTINTONATION_H_

#include "Scale.h"
#include "Tuning.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// Just-intonation corrections for the song's EDO notes. Every scale names a
// gamut (Gamut.h, scaleGamut()); a scale with none is tempered and gets no
// corrections. A correction is how many cents a gamut note's exact ratio sits
// from its step's equal-tempered pitch.
//
// The rule is relative to the key alone: each key (step above the tonic, whole
// octaves ignored, they are pure in every EDO) gets the gamut note whose
// nearest step in the current tuning is that key. Where several notes have the
// same key, a degree of the song's scale has it before any other
// (JustScale::keyPriority()), and of two alike the one nearer to the key
// in cents; where none does, the key stays tempered. There is no search for
// simple ratios and no chord context, so some triads are a comma off: in C
// major the D-A fifth is 40/27. A fixed note set cannot have every fifth and
// third pure.
namespace just_intonation {

// The notes of the largest gamut and the steps of the finest tuning there are, which is what the fixed arrays hold.
constexpr std::size_t largestGamut() {
  std::size_t most = 0;
  for (auto scale : kAllScales) most = std::max(most, scaleGamut(scale).size());
  return most;
}
constexpr int largestEdo() {
  int most = 0;
  for (auto tuning : kPitchedTunings) most = std::max(most, edoStepsFor(tuning));
  return most;
}

// The correction of every gamut note, by its nearest step above the key: the
// exact ratio's cents minus the step's equal-tempered cents. Empty for a scale
// with no gamut. Fixed-size, so the audio thread can hold a copy.
struct ScaleCorrections {
  static constexpr int kMaxSteps = largestEdo();
  int edo = 0; // 0: no gamut
  int key = 0; // the key's pitch class
  std::array<double, kMaxSteps> cents{};
  std::array<bool, kMaxSteps> present{};
  // The gamut note's ratio for each step, within the step's own octave above
  // the key (a ratio whose nearest step is a whole octave counts as below it).
  std::array<Ratio, kMaxSteps> ratios{};
  // Every note of the gamut, also those another has the step of: a note whose own correction is given is the one
  // it is tuned to, whatever its key's note is.
  struct Tuned {
    int step = 0;
    double cents = 0.0;
    Ratio ratio;
    int priority = 0; // JustScale::keyPriority()
    bool operator==(const Tuned &) const = default;
  };
  std::array<Tuned, largestGamut()> notes{};
  int note_count = 0;

  bool empty() const { return edo == 0; }
  // The exact correction (cents, not yet rounded to what a note's fx can hold,
  // see Note::tuningCorrectionFx()) for an absolute note value, if its key has
  // a gamut note.
  std::optional<double> forNote(int note_value) const;
  // A note's just ratio to the key in the octave at or below it, `ratio`
  // times 2^`octaves`, if its key has a gamut note.
  struct NoteRatio {
    Ratio ratio;
    int octaves = 0;
  };
  // With the correction it is written with, the ratio that has it.
  std::optional<NoteRatio> ratioForNote(int note_value, std::optional<double> correction_cents = std::nullopt) const;
  // The note of the gamut a corrected note is tuned to, if any (CorrectedNote).
  const Tuned * tunedTo(int note_value, double correction_cents) const;
  bool operator==(const ScaleCorrections & o) const {
    return edo == o.edo && key == o.key && cents == o.cents && present == o.present && ratios == o.ratios && note_count == o.note_count && notes == o.notes;
  }
};

// `key` is a full note value of which only the pitch class counts (-1 reads as C).
ScaleCorrections scaleCorrectionsFor(Tuning tuning, Scale scale, int key);
}

#endif
