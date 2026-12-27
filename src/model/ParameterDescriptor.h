#ifndef _PARAMETERDESCRIPTOR_H_
#define _PARAMETERDESCRIPTOR_H_

#include <utility>
#include <vector>

// The parameters a routing can move. The audio side knows a parameter by
// this, never by its name.
enum class ModulationTarget { NONE,
                              SOUNDFONT_CUTOFF,
                              RESONANT_FILTER_CUTOFF,
                              FM_INDEX,
                              PITCH,
                              VOLUME };

// What a parameter is called, what it means and between which values it lies.
// An effect's settings are these (effects/EffectParameters.h), known by the
// attribute they are stored under. So are the parameters a routing can move,
// which need no attribute of their own and are known by a name of their own.
struct ParameterDescriptor {
  enum class Kind { VALUE,
                    WHOLE,
                    CHOICE,
                    SWITCH };
  enum class Unit { NONE,
                    PERCENT,
                    SECONDS,
                    MILLISECONDS,
                    HERTZ,
                    DECIBELS,
                    DEGREES,
                    CENTS,
                    PER_SECOND,
                    ROWS,
                    BITS };
  // SQUARE gives more room near the low end, for a range that starts at 0.
  enum class Taper { LINEAR,
                     LOG,
                     SQUARE };
  // What a routing's depth counts in: the value is multiplied by 2^offset, moved
  // by so many cents, or made so many decibels louder.
  enum class Offset { OCTAVES,
                      CENTS,
                      DECIBELS };

  const char * name; // the attribute, or the name a routing's target has in a song file
  const char * label;
  Kind kind = Kind::VALUE;
  Unit unit = Unit::NONE;
  float min = 0.0f, max = 1.0f; // what an editor offers; a song may hold a value outside it
  Taper taper = Taper::LINEAR;
  std::vector<std::pair<const char *, const char *> > choices; // the stored text, and what to call it
  bool more = false;                                           // seldom turned: an editor may put it behind the others

  ModulationTarget target = ModulationTarget::NONE;
  bool around_track = false; // the node that has it can be modulated around a track, not only inside each voice
  Offset offset = Offset::OCTAVES;

  // Turned from the middle: a level that is raised or lowered, a direction.
  bool isBipolar() const { return min < 0.0f && max == -min; }
};

inline const ParameterDescriptor kSoundFontCutoff = {
    "soundfont.cutoff", "Filter cutoff", ParameterDescriptor::Kind::VALUE, ParameterDescriptor::Unit::HERTZ, 20.0f, 20000.0f, ParameterDescriptor::Taper::LOG, {}, false, ModulationTarget::SOUNDFONT_CUTOFF, false};
inline const ParameterDescriptor kResonantFilterCutoff = {
    "resonantFilter.cutoff", "Resonant filter cutoff", ParameterDescriptor::Kind::VALUE, ParameterDescriptor::Unit::HERTZ, 20.0f, 20000.0f, ParameterDescriptor::Taper::LOG, {}, false, ModulationTarget::RESONANT_FILTER_CUTOFF, true};
// How far routings can drive an FM voice's index, in radians: beyond this
// the sidebands fold back from half the sample rate.
constexpr float kMaxModulatedFmIndex = 16.0f;
inline const ParameterDescriptor kFmIndex = {
    "fm.index", "Modulation index", ParameterDescriptor::Kind::VALUE, ParameterDescriptor::Unit::NONE, 0.0f, kMaxModulatedFmIndex, ParameterDescriptor::Taper::SQUARE, {}, false, ModulationTarget::FM_INDEX, false};
// A note's pitch, on an instrument that can move it while the note sounds.
inline const ParameterDescriptor kNotePitch = {
    "note.pitch", "Pitch", ParameterDescriptor::Kind::VALUE, ParameterDescriptor::Unit::CENTS, -2400.0f, 2400.0f, ParameterDescriptor::Taper::LINEAR, {}, false, ModulationTarget::PITCH, false, ParameterDescriptor::Offset::CENTS};
// The level of what the track's instrument plays.
inline const ParameterDescriptor kTrackVolume = {
    "track.volume", "Volume", ParameterDescriptor::Kind::VALUE, ParameterDescriptor::Unit::DECIBELS, -48.0f, 48.0f, ParameterDescriptor::Taper::LINEAR, {}, false, ModulationTarget::VOLUME, false, ParameterDescriptor::Offset::DECIBELS};

// The largest depth a routing can have, either way.
constexpr float maxRoutingDepth(ParameterDescriptor::Offset offset) {
  return offset == ParameterDescriptor::Offset::CENTS ? 2400.0f : offset == ParameterDescriptor::Offset::DECIBELS ? 48.0f : 16.0f;
}
constexpr const char * routingDepthUnit(ParameterDescriptor::Offset offset) {
  return offset == ParameterDescriptor::Offset::CENTS ? "cents" : offset == ParameterDescriptor::Offset::DECIBELS ? "dB" : "octaves";
}

#endif
