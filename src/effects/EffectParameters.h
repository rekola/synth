#ifndef _EFFECTPARAMETERS_H_
#define _EFFECTPARAMETERS_H_

#include "../model/ParameterDescriptor.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class SongObject;

// What the settings of the effects are, for the bus effects and the track effects
// alike. A setting's default is asked of the effect, since a preset decides it
// (defaultEffectValues()).

// The settings of the effect stored under `element`, in the order an editor
// shows them; a preset, where the effect has any, is a CHOICE named "preset".
// Empty for an element that is no effect.
const std::vector<ParameterDescriptor> & effectParameters(std::string_view element);
const ParameterDescriptor * findEffectParameter(std::string_view element, std::string_view name);

// Attribute name to text, for every setting, also those at their default.
using EffectValues = std::map<std::string, std::string>;
EffectValues effectValues(const SongObject & effect);
// What the settings are when nothing but the preset has been chosen. For a
// track effect with none, those a new one is added with.
EffectValues defaultEffectValues(std::string_view element, const std::string & preset);

// Sets one setting as its text, on an effect that is being edited
// (Song::editBusEffect(), Song::editTrack()).
void setEffectValue(SongObject & effect, const std::string & name, const std::string & text);
// Every setting back to what `preset` gives. An effect that is off stays off.
void chooseEffectPreset(SongObject & effect, const std::string & preset);
// Whether choosing the preset again would change anything: what it leaves alone does not count.
bool differsFromPreset(std::string_view element, const EffectValues & values, const EffectValues & preset);

float effectNumber(const EffectValues & values, const std::string & name, float fallback = 0.0f);
std::string effectNumberText(float value);

#endif
