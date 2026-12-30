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

  // Code-only presets. These are deliberately approximate musical defaults,
  // not a claim that an acoustic instrument glides linearly in real life.
  static constexpr PitchArticulation keyedSlur() { return duration(18.0); }
  static constexpr PitchArticulation brassSlur() { return duration(30.0); }
  static constexpr PitchArticulation coordinatedGlide() { return {}; }
  static constexpr PitchArticulation frettedHammer() { return speed(10000.0); }
  static constexpr PitchArticulation bowedSlide() { return speed(4000.0); }
  static constexpr PitchArticulation fretlessSlide() { return speed(2400.0); }

  double milliseconds(double distance_cents) const {
    return mode == Mode::SPEED ? 1000.0 * distance_cents / value : value;
  }

  // GM bank 0 defines the instrument identities; never infer a policy
  // from a mutable display name or apply bank-0 semantics to custom banks.
  static constexpr PitchArticulation generalMidi(int bank, int program) {
    if (bank == 128) return strike();
    if (bank != 0) return coordinatedGlide();
    if (program >= 0 && program <= 20) return strike(); // piano, pitched percussion, organ
    if (program >= 21 && program <= 23) return keyedSlur(); // free reeds
    if (program >= 24 && program <= 30) return frettedHammer();
    if (program >= 40 && program <= 43) return bowedSlide(); // solo bowed strings
    if (program >= 64 && program <= 67) return brassSlur(); // saxophones: reed/lip slur
    if (program >= 68 && program <= 79) return keyedSlur(); // keyed reeds and flutes
    if (program >= 112 && program <= 127) return strike(); // percussion and sound effects
    switch (program) {
      case 31: // guitar harmonics
      case 36: case 37: // slap/pop bass: emphasize the fresh attack
      case 45: case 46: case 47: // pizzicato, harp, timpani
      case 55: // orchestra hit
      case 107: case 108: // koto, kalimba
        return strike();
      case 33: case 34: // finger/pick electric bass
      case 104: case 105: // sitar, banjo
        return frettedHammer();
      case 32: case 35: case 106: // upright/fretless bass, shamisen
        return fretlessSlide();
      case 110: // fiddle
        return bowedSlide();
      case 56: case 59: // trumpet, muted trumpet: slur rather than a long slide
      case 58: case 60: // tuba and French horn
        return brassSlur();
      case 109: case 111: // bagpipe, shehnai
        return keyedSlur();
      // Trombone, brass/strings ensembles, voice, synth voice and general
      // sustained sounds: coordinated arrival, also for unequal intervals.
      default: return coordinatedGlide();
    }
  }
};
