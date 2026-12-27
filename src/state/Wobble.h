#ifndef _WOBBLE_H_
#define _WOBBLE_H_

#include <algorithm>
#include <cmath>
#include <numbers>

// One row of a vibrato or tremolo command: a sine over `frames` frames.
struct Wobble {
  bool tremolo = false;       // the volume, else the pitch
  float depth = 0.0f;         // the widest swing: cents either way, or decibels down
  double phase = 0.0;         // in cycles, at the row's start
  double cycles_per_frame = 0.0;
  int frames = 0;
};

// The widest depths the commands can ask for.
constexpr float kMaxVibratoCents = 15.0f * 100.0f / 16.0f;
constexpr float kMaxTremoloDecibels = 15.0f * 1.5f;

// The value of the row that is running, a frame at a time. A vibrato takes it at
// once, a change of pitch making no click, so that a note struck after a seek
// sounds as it would have. A tremolo's level changes no faster than the widest
// depth in kTremoloRampSeconds.
constexpr double kTremoloRampSeconds = 0.005;

class WobbleState {
 public:
  void start(const Wobble & row) {
    row_ = row;
    elapsed_ = 0;
    if (!row_.tremolo) value_ = target();
  }
  void stop() {
    row_.frames = elapsed_ = 0;
    if (!row_.tremolo) value_ = 0.0f;
  }
  // Something to add: a row is running, or the value is still on its way back.
  bool active() const { return elapsed_ < row_.frames || value_ != 0.0f; }
  // Frames left of the running row, 0 when none is.
  int framesLeft() const { return row_.frames - elapsed_; }
  float value() const { return value_; }

  float next(int sample_rate) {
    const float wanted = elapsed_ < row_.frames ? target() : 0.0f;
    if (elapsed_ < row_.frames) elapsed_++;
    if (!row_.tremolo) return value_ = wanted;
    const float step = static_cast<float>(kMaxTremoloDecibels / (kTremoloRampSeconds * sample_rate));
    value_ += std::clamp(wanted - value_, -step, step);
    return value_;
  }

 private:
  // The sine at the coming frame. A vibrato starts at the note's own pitch, a
  // tremolo at its own level.
  float target() const {
    const double angle = 2.0 * std::numbers::pi * (row_.phase + elapsed_ * row_.cycles_per_frame);
    return row_.depth * static_cast<float>(row_.tremolo ? 0.5 * (std::cos(angle) - 1.0) : std::sin(angle));
  }

  Wobble row_;
  int elapsed_ = 0;
  float value_ = 0.0f;
};

#endif
