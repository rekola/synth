#include "JustIntonation.h"
#include "CorrectedNote.h"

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
  CorrectedNote means(correction_cents);
  const int step = (((note_value - key) % edo) + edo) % edo;
  const Tuned * nearest = nullptr;
  for (int i = 0; i < note_count; i++) {
    auto & note = notes[static_cast<size_t>(i)];
    if (note.step == step && means.offer(note.cents, note.priority)) nearest = &note;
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

  // Each note goes to its nearest step.
  std::array<int, ScaleCorrections::kMaxSteps> priorities{};
  std::array<double, ScaleCorrections::kMaxSteps> error{};
  for (const auto & note : just->gamut) {
    int step = ((note.ratio.steps(edo) % edo) + edo) % edo;
    auto index = static_cast<size_t>(step);
    const int priority = just->keyPriority(note);
    const double correction = note.ratio.correctionCents(edo);
    double off = std::fabs(correction);
    // A ratio whose nearest step is the octave stands for the step at 0.
    const Ratio ratio = note.ratio.steps(edo) >= edo ? note.ratio / 2 : note.ratio;
    out.notes[static_cast<size_t>(out.note_count++)] = {step, correction, ratio, priority};
    if (out.present[index]) {
      bool better = priority != priorities[index] ? priority < priorities[index] : off < error[index] - 1e-9;
      if (!better) continue;
    }
    out.cents[index] = correction;
    out.present[index] = true;
    out.ratios[index] = ratio;
    priorities[index] = priority;
    error[index] = off;
  }
  return out;
}
}
