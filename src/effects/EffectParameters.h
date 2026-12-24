#ifndef _EFFECTPARAMETERS_H_
#define _EFFECTPARAMETERS_H_

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class SongObject;

// What an effect's settings are called, what they mean and between which
// values an editor turns them; for the bus effects and the track effects
// alike. A setting is known by the attribute it is stored under. Its default
// is asked of the effect, since a preset decides it (defaultEffectValues()).
struct EffectParameter {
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

  const char * name; // the attribute
  const char * label;
  Kind kind = Kind::VALUE;
  Unit unit = Unit::NONE;
  float min = 0.0f, max = 1.0f; // what an editor offers; a song may hold a value outside it
  Taper taper = Taper::LINEAR;
  std::vector<std::pair<const char *, const char *> > choices; // the stored text, and what to call it
  bool more = false;                                           // seldom turned: an editor may put it behind the others

  // Turned from the middle: a level that is raised or lowered, a direction.
  bool isBipolar() const { return min < 0.0f && max == -min; }
};

// The settings of the effect stored under `element`, in the order an editor
// shows them; a preset, where the effect has any, is a CHOICE named "preset".
// Empty for an element that is no effect.
const std::vector<EffectParameter> & effectParameters(std::string_view element);
const EffectParameter * findEffectParameter(std::string_view element, std::string_view name);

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
