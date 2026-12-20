#pragma once

#include <algorithm>
#include <cmath>

// Level metering shared by the audio meters: one dB mapping so every meter reads
// the same level the same way, and the smoothing of a shown level and its peak.
namespace level_meter {

// A linear RMS level's position on a meter: 0 at kFloorDb or below
// (silence, and TrackInfo's -1 "no reading yet" too), 1 at full scale.
// dB-mapped so quiet material still shows.
constexpr float kFloorDb = -60.0f;
inline float fraction(float linear) {
  if (linear <= 0.0f) return 0.0f;
  return std::clamp((20.0f * std::log10(linear) - kFloorDb) / -kFloorDb, 0.0f, 1.0f);
}

// A fraction in whole steps of what a meter can draw: a cell of glyphs shows eighths, a picture its pixels. A
// change smaller than that shows nothing, so it asks for no redraw.
constexpr int kGlyphStepsPerRow = 8;
inline int steps(float fraction, int levels) { return static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * static_cast<float>(levels) + 0.5f); }

// The steps a meter shows, with a dead band: a level that ripples by less than a step around a step
// boundary (a sustained note) keeps the step it last had, and changes only once it has moved a whole
// step away. The error is under a step, which is a pixel or an eighth of a cell.
class StepHold {
 public:
  int update(float fraction, int levels) {
    float target = std::clamp(fraction, 0.0f, 1.0f) * static_cast<float>(levels);
    bool at_end = target <= 0.0f || target >= static_cast<float>(levels);
    if (at_end || std::fabs(target - static_cast<float>(held_)) >= 1.0f) held_ = static_cast<int>(target + 0.5f);
    return held_;
  }

 private:
  int held_ = 0;
};

// Accumulate every measurement between two presentations. The bar is the
// most recent RMS; the marker and clip lamp retain short transients.
struct IntervalReading {
  float level = 0.0f;
  float peak = 0.0f;
  bool clipped = false;
};

class IntervalMeter {
 public:
  void feed(float rms, bool clipping = false) {
    // Maxima can be accumulated in linear units; convert only for a frame.
    level_ = std::max(0.0f, rms);
    peak_ = std::max(peak_, level_);
    clipped_ |= clipping;
  }

  IntervalReading take() {
    IntervalReading reading{fraction(level_), fraction(std::max(level_, peak_)), clipped_};
    peak_ = 0.0f;
    clipped_ = false;
    return reading;
  }

  bool atRest() const {
    static const float floor = std::pow(10.0f, kFloorDb / 20.0f);
    return level_ <= floor && peak_ <= floor && !clipped_;
  }

 private:
  float level_ = 0.0f, peak_ = 0.0f;
  bool clipped_ = false;
};

// A displayed level's rise and fall, so a low note doesn't make the bar
// jump between the peaks and zero crossings of successive short blocks.
// Fed the linear RMS of each block; the smoothing is done on power (never
// on RMS or dB values, which still ripple), and the shown level then falls
// at a fixed dB rate.
class Ballistics {
 public:
  static constexpr float kIntegrationSeconds = 0.08f;
  static constexpr float kReleaseDbPerSecond = 120.0f;
  static constexpr float kSilenceDb = -100.0f;

  Ballistics() = default;
  explicit Ballistics(float release_db_per_second) : release_db_per_second_(release_db_per_second) {}

  // Returns the level to display as a linear RMS.
  float update(float rms, float dt_seconds) {
    rms = std::max(rms, 0.0f); // "no reading yet" is silence
    float weight = dt_seconds > 0.0f ? 1.0f - std::exp(-dt_seconds / kIntegrationSeconds) : 0.0f;
    power_ += (rms * rms - power_) * weight;
    float target_db = power_ > 1e-10f ? 10.0f * std::log10(power_) : kSilenceDb;
    shown_db_ = target_db >= shown_db_ ? target_db : std::max(target_db, shown_db_ - release_db_per_second_ * dt_seconds);
    return shown_db_ <= kSilenceDb ? 0.0f : std::pow(10.0f, shown_db_ / 20.0f);
  }

 private:
  float release_db_per_second_ = kReleaseDbPerSecond;
  float power_ = 0.0f;
  float shown_db_ = kSilenceDb;
};

// A peak marker: follows a rising level at once, holds still for a moment, then
// falls like a dropped weight: the speed starts at nothing and grows, so it
// leaves the held level gently and is never slower than a bar for long. It
// lands on the bar and then follows it. Works on a meter's 0..1 fraction, so it
// doesn't depend on the meter's size.
class PeakHold {
 public:
  static constexpr float kHoldSeconds = 0.3f;
  static constexpr float kFallAcceleration = 6.0f; // fractions per second squared

  float update(float fraction, float dt_seconds) {
    if (fraction >= held_) {
      held_ = fraction;
      hold_left_ = kHoldSeconds;
      speed_ = 0.0f;
    } else if (hold_left_ > 0.0f) {
      hold_left_ -= dt_seconds;
    } else {
      speed_ += kFallAcceleration * dt_seconds;
      held_ = std::max(fraction, held_ - speed_ * dt_seconds);
      if (held_ <= fraction) speed_ = 0.0f;
    }
    return held_;
  }

 private:
  float held_ = 0.0f;
  float hold_left_ = 0.0f;
  float speed_ = 0.0f;
};

// A clip lamp: the audio says whether a block clipped, which is gone by the next one, so the lamp
// stays lit for kHoldSeconds after the last block that did.
class ClipHold {
 public:
  static constexpr float kHoldSeconds = 2.0f;

  // Whether the lamp is lit, after `dt_seconds` more.
  bool update(bool clipping, float dt_seconds) {
    if (clipping)
      left_ = kHoldSeconds;
    else
      left_ = std::max(0.0f, left_ - dt_seconds);
    return left_ > 0.0f;
  }
  bool lit() const { return left_ > 0.0f; }

 private:
  float left_ = 0.0f;
};

} // namespace level_meter
