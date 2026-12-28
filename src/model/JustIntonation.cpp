#include "JustIntonation.h"
#include "Note.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace just_intonation {

std::optional<double> ScaleCorrections::forNote(int note_value) const {
  if (edo <= 0) return std::nullopt;
  auto step = static_cast<size_t>((((note_value - key) % edo) + edo) % edo);
  if (!present[step]) return std::nullopt;
  return cents[step];
}

std::optional<ScaleCorrections::NoteRatio> ScaleCorrections::ratioForNote(int note_value, std::optional<double> correction_cents) const {
  if (edo <= 0) return std::nullopt;
  const int from_key = note_value - key;
  const int octaves = from_key >= 0 ? from_key / edo : -((-from_key + edo - 1) / edo);
  auto step = static_cast<size_t>(from_key - octaves * edo);
  if (correction_cents) {
    if (auto note = tunedTo(note_value, *correction_cents)) return NoteRatio{note->ratio, octaves};
  }
  if (!present[step]) return std::nullopt;
  return NoteRatio{ratios[step], octaves};
}

const ScaleCorrections::Tuned * ScaleCorrections::tunedTo(int note_value, double correction_cents) const {
  if (edo <= 0) return nullptr;
  constexpr double kTolerance = 1.0;
  const int step = (((note_value - key) % edo) + edo) % edo;
  const Tuned * nearest = nullptr;
  for (int i = 0; i < note_count; i++) {
    auto & note = notes[static_cast<size_t>(i)];
    const double off = std::fabs(note.cents - correction_cents);
    if (note.step != step || off > kTolerance) continue;
    if (!nearest || off < std::fabs(nearest->cents - correction_cents)) nearest = &note;
  }
  return nearest;
}

ScaleCorrections scaleCorrectionsFor(Tuning tuning, Scale scale, int key) {
  ScaleCorrections out;
  int edo = edoStepsFor(tuning);
  auto just = justScale(scale);
  if (edo <= 0 || edo > ScaleCorrections::kMaxSteps || !just) return out;
  out.edo = edo;
  out.key = ((std::max(key, 0) % edo) + edo) % edo;


  // Each note goes to its nearest step. A step several share is held by the one
  // in the scale, else the one closer to it.
  std::array<bool, ScaleCorrections::kMaxSteps> in_scale{};
  std::array<double, ScaleCorrections::kMaxSteps> error{};
  for (const auto & note : just->gamut) {
    int step = ((note.ratio.steps(edo) % edo) + edo) % edo;
    auto index = static_cast<size_t>(step);
    bool member = just->contains(note);
    const double correction = note.ratio.correctionCents(edo);
    double off = std::fabs(correction);
    // A ratio whose nearest step is the octave stands for the step at 0.
    const Ratio ratio = note.ratio.steps(edo) >= edo ? note.ratio / 2 : note.ratio;
    if (out.note_count < ScaleCorrections::kMaxNotes) out.notes[static_cast<size_t>(out.note_count++)] = {step, correction, ratio};
    if (out.present[index]) {
      bool better = member != in_scale[index] ? member : off < error[index] - 1e-9;
      if (!better) continue;
    }
    out.cents[index] = correction;
    out.present[index] = true;
    out.ratios[index] = ratio;
    in_scale[index] = member;
    error[index] = off;
  }
  return out;
}
}
