#ifndef _MODULATOR_H_
#define _MODULATOR_H_

#include "../dsp/Lfo.h"
#include "ParameterDescriptor.h"

#include <string>
#include <string_view>
#include <vector>

class InstrumentPool;
class ParameterSource;
class Track;

// A track's modulator: an oscillator and the parameter it moves.
struct Modulator {
  // As it is written: a target nothing on the track has stays, and does nothing.
  std::string target;
  // Moves the resonant filter around the track rather than the one in each voice.
  bool around_track = false;
  dsp::LfoSettings lfo;

  bool operator==(const Modulator &) const = default;

  void loadParameters(const ParameterSource & input);
  void storeParameters(ParameterSource & output) const;
};

// The descriptor of the parameter a song file calls `name`, or null.
const ParameterDescriptor * findModulationTarget(std::string_view name);

// The name a shape has in a song file, and the shape a name has (the sine for no name).
const char * lfoShapeName(dsp::LfoSettings::Shape shape);
dsp::LfoSettings::Shape lfoShapeOf(std::string_view name);

// A parameter a track's modulator can move.
struct ModulationChoice {
  const ParameterDescriptor * parameter;
  bool around_track;
  // The nodes that have it, all moved together.
  std::vector<const Track *> nodes;
};

// What the track `track_id` under `master` has to move: what is in its instrument,
// outermost first, then the filters around it that wrap this track alone.
std::vector<ModulationChoice> modulationChoices(const Track & master, int track_id, const InstrumentPool & pool);
// The one `modulator` is aimed at, or null if there is none such.
const ModulationChoice * findChoice(const std::vector<ModulationChoice> & choices, const Modulator & modulator);

// The instrument track a resonant filter around it takes its modulator from:
// the only track under `effect`, or null.
const Track * soleTrackUnder(const Track & effect);

#endif
