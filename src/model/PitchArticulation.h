#pragma once

// Automatic keyboard articulation, not a playback capability. Explicit
// tracker effects remain independent, and the actual voice still decides
// if it can bend. Values are code defaults, not serialized instrument data.
struct PitchArticulation {
  enum class Mode { DURATION, SPEED, STRIKE };
  Mode mode = Mode::DURATION;
  double value = 45.0; // milliseconds (DURATION), cents/second (SPEED)

  static constexpr PitchArticulation duration(double ms) { return {Mode::DURATION, ms}; }
  static constexpr PitchArticulation speed(double cents_per_second) { return {Mode::SPEED, cents_per_second}; }
  static constexpr PitchArticulation strike() { return {Mode::STRIKE, 0.0}; }

  double milliseconds(double distance_cents) const {
    return mode == Mode::SPEED ? 1000.0 * distance_cents / value : value;
  }

  // GM bank 0 defines the instrument identities; never infer a policy
  // from a mutable display name or apply bank-0 semantics to custom banks.
  static constexpr PitchArticulation generalMidi(int bank, int program) {
    if (bank == 128) return strike();
    if (bank != 0) return {};
    if (program >= 0 && program <= 15) return strike(); // piano and chromatic percussion
    if (program >= 24 && program <= 30) return speed(10000.0); // fretted strings
    if (program == 35) return speed(2400.0); // fretless bass, a continuous slide
    // Trombone, choir, synth voice and general sustained sounds: coordinated
    // arrival. The defaults are starting points to tune by ear.
    return {};
  }
};
