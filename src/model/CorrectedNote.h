#pragma once

#include "Note.h"

#include <cmath>
#include <optional>
#include <utility>

// Of the gamut's notes on one key, the one a written correction means: the nearest. Ratios 2401/2400 (0.7 cents) apart can
// be written alike where a correction is too large for fractions of a cent: of those that are written so, the one a note on the
// key is by default (JustScale::keyPriority()).
class CorrectedNote {
 public:
  explicit CorrectedNote(double cents) : cents_(cents) {}
  // Whether this note is a better answer than those offered before it.
  bool offer(double correction_cents, int priority) {
    // Finer than a comma, wider than a correction written in whole cents.
    constexpr double kTolerance = 1.0;
    const double off = std::fabs(correction_cents - cents_);
    if (off > kTolerance) return false;
    const Rank rank{Note::quantizeTuningCorrection(correction_cents) == cents_ ? priority : kFar, off};
    if (best_ && !(rank < *best_)) return false;
    best_ = rank;
    return true;
  }

 private:
  using Rank = std::pair<int, double>;
  static constexpr int kFar = 4; // after every priority
  double cents_;
  std::optional<Rank> best_;
};
