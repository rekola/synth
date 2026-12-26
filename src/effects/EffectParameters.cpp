#include "EffectParameters.h"

#include "../bus/BusEffectRegistry.h"
#include "../model/Track.h"
#include "../model/TrackNodes.h"
#include "EffectRegistry.h"
#include "Equalizer.h"

#include <cmath>
#include <unordered_map>

namespace {

using Kind = ParameterDescriptor::Kind;
using Unit = ParameterDescriptor::Unit;
using Taper = ParameterDescriptor::Taper;
using Choices = std::vector<std::pair<const char *, const char *>>;
using Parameters = std::vector<ParameterDescriptor>;

ParameterDescriptor value(const char * name, const char * label, Unit unit, float min, float max, Taper taper = Taper::LINEAR) {
  return {name, label, Kind::VALUE, unit, min, max, taper, {}, false};
}
ParameterDescriptor whole(const char * name, const char * label, float min, float max) { return {name, label, Kind::WHOLE, Unit::NONE, min, max, Taper::LINEAR, {}, false}; }
ParameterDescriptor choice(const char * name, const char * label, Choices choices) { return {name, label, Kind::CHOICE, Unit::NONE, 0, 1, Taper::LINEAR, std::move(choices), false}; }
ParameterDescriptor flag(const char * name, const char * label) { return {name, label, Kind::SWITCH, Unit::NONE, 0, 1, Taper::LINEAR, {}, false}; }
ParameterDescriptor more(ParameterDescriptor parameter) {
  parameter.more = true;
  return parameter;
}

const Choices kFilterTypes = {{"lowpass", "Low-pass"}, {"highpass", "High-pass"}, {"bandpass", "Band-pass"}, {"notch", "Notch"}, {"peak", "Peak"}, {"lowshelf", "Low shelf"}, {"highshelf", "High shelf"}};

void addEnvelope(Parameters & out, bool main) {
  Parameters envelope = {
      value("attack", "Attack", Unit::SECONDS, 0.0f, 10.0f, Taper::SQUARE),
      value("hold", "Hold", Unit::SECONDS, 0.0f, 10.0f, Taper::SQUARE),
      value("decay", "Decay", Unit::SECONDS, 0.0f, 20.0f, Taper::SQUARE),
      value("sustain", "Sustain", Unit::PERCENT, 0.0f, 1.0f),
      value("release", "Release", Unit::SECONDS, 0.0f, 20.0f, Taper::SQUARE),
      more(value("keynumToHold", "Key to hold", Unit::CENTS, -1200.0f, 1200.0f)),
      more(value("keynumToDecay", "Key to decay", Unit::CENTS, -1200.0f, 1200.0f)),
  };
  for (auto & parameter : envelope) out.push_back(main ? parameter : more(parameter));
}

Parameters equalizerParameters() {
  // The attribute names live here for good: the table points into them.
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (int band = 1; band <= Equalizer::kBands; band++)
      for (auto part : {"Type", "Freq", "Gain", "Q", "On"}) out.push_back("b" + std::to_string(band) + part);
    return out;
  }();
  Parameters out;
  for (size_t i = 0; i < names.size(); i += 5) {
    out.push_back(choice(names[i].c_str(), "Type", kFilterTypes));
    out.push_back(value(names[i + 1].c_str(), "Freq", Unit::HERTZ, Equalizer::kMinFreq, Equalizer::kMaxFreq, Taper::LOG));
    out.push_back(value(names[i + 2].c_str(), "Gain", Unit::DECIBELS, Equalizer::kMinGainDb, Equalizer::kMaxGainDb));
    out.push_back(value(names[i + 3].c_str(), "Q", Unit::NONE, Equalizer::kMinQ, Equalizer::kMaxQ, Taper::LOG));
    out.push_back(flag(names[i + 4].c_str(), "On"));
  }
  return out;
}

const std::unordered_map<std::string_view, Parameters> & tables() {
  static const std::unordered_map<std::string_view, Parameters> tables = [] {
    const auto level = value("wet", "Level", Unit::DECIBELS, 0.0f, 1.0f, Taper::SQUARE);
    const auto chain = value("chainSend", "To A", Unit::PERCENT, 0.0f, 1.0f);
    std::unordered_map<std::string_view, Parameters> t;
    t["reverb"] = {
        choice("preset", "Preset", {{"", "Default"}, {"room", "Room"}, {"hall", "Hall"}, {"cathedral", "Cathedral"}, {"plate", "Plate"}, {"ambient", "Ambient"}}),
        value("size", "Size", Unit::NONE, 0.1f, 3.0f, Taper::LOG),
        value("decay", "Decay", Unit::SECONDS, 0.1f, 20.0f, Taper::LOG),
        value("damping", "Damping", Unit::PERCENT, 0.0f, 1.0f),
        value("preDelay", "Pre-delay", Unit::SECONDS, 0.0f, 0.2f),
        level,
        chain,
    };
    t["delay"] = {
        choice("preset", "Preset", {{"", "Default"}, {"slapback", "Slapback"}, {"pingpong", "Ping-pong"}, {"orbit", "Orbit"}, {"recede", "Recede"}, {"dub", "Dub"}}),
        value("baseRows", "Time", Unit::ROWS, 1.0f / 16.0f, 4.0f, Taper::LOG),
        value("feedback", "Feedback", Unit::PERCENT, 0.0f, 0.95f),
        value("damping", "Damping", Unit::PERCENT, 0.0f, 1.0f),
        choice("pattern", "Pattern", {{"static", "Static"}, {"pingpong", "Ping-pong"}, {"orbit", "Orbit"}, {"recede", "Recede"}}),
        value("patternSpeed", "Speed", Unit::NONE, 0.0f, 90.0f),
        level,
        chain,
    };
    t["granular"] = {
        choice("preset", "Preset", {{"", "Default"}, {"shimmer", "Shimmer"}, {"cloud", "Cloud"}, {"glitch", "Glitch"}, {"wash", "Wash"}, {"scatter", "Scatter"}}),
        value("grainSize", "Grain", Unit::MILLISECONDS, 10.0f, 200.0f, Taper::LOG),
        value("density", "Density", Unit::PER_SECOND, 1.0f, 100.0f, Taper::LOG),
        value("scanPosition", "Position", Unit::SECONDS, 0.0f, 5.0f),
        value("scanJitter", "Scan \u00b1", Unit::SECONDS, 0.0f, 2.0f, Taper::SQUARE),
        value("pitchScatter", "Pitch \u00b1", Unit::CENTS, 0.0f, 2400.0f, Taper::SQUARE),
        value("amplitudeJitter", "Level \u00b1", Unit::PERCENT, 0.0f, 1.0f),
        value("azimuth", "Azimuth", Unit::DEGREES, -180.0f, 180.0f),
        value("elevation", "Elevation", Unit::DEGREES, -90.0f, 90.0f),
        value("directionScatter", "Spread", Unit::DEGREES, 0.0f, 180.0f),
        flag("freeze", "Freeze"),
        level,
        chain,
    };
    t["haze"] = {
        choice("preset", "Preset", {{"", "Glue"}, {"body", "Body"}, {"crunch", "Crunch"}, {"slap", "Slap"}, {"hash", "Hash"}, {"air", "Air"}}),
        value("drive", "Drive", Unit::DECIBELS, 0.0f, 36.0f),
        choice("shape", "Shape", {{"tanh", "Tanh"}, {"asym", "Asym"}, {"softclip", "Soft"}, {"fold", "Fold"}}),
        value("bias", "Bias", Unit::PERCENT, 0.0f, 1.0f),
        value("hpf", "Low cut", Unit::HERTZ, 20.0f, 8000.0f, Taper::LOG),
        value("lpf", "High cut", Unit::HERTZ, 200.0f, 16000.0f, Taper::LOG),
        value("tilt", "Tilt", Unit::DECIBELS, -12.0f, 12.0f),
        value("trim", "Trim", Unit::DECIBELS, -12.0f, 12.0f),
        choice("predelay", "Pre-delay", {{"1/256", "1/256"}, {"1/128", "1/128"}, {"1/64", "1/64"}}),
        value("diffusion", "Diffusion", Unit::PERCENT, 0.0f, 1.0f),
        level,
        chain,
    };

    const auto mix = value("mix", "Mix", Unit::PERCENT, 0.0f, 1.0f);
    const auto aftertouch = more(flag("aftertouch", "Aftertouch"));
    // A chorus, a distortion or a tape places what it makes itself.
    const Parameters place = {
        more(value("azimuth", "Azimuth", Unit::DEGREES, -180.0f, 180.0f)),
        more(value("elevation", "Elevation", Unit::DEGREES, -90.0f, 90.0f)),
    };
    t["amplifier"] = {value("gain", "Gain", Unit::DECIBELS, -36.0f, 36.0f)};
    t["biquadFilter"] = {
        choice("type", "Type", kFilterTypes),
        value("fc", "Freq", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        value("Q", "Q", Unit::NONE, 0.1f, 18.0f, Taper::LOG),
        value("peakGainDB", "Gain", Unit::DECIBELS, -24.0f, 24.0f),
        aftertouch,
    };
    addEnvelope(t["biquadFilter"], false);
    t["resonantFilter"] = {
        value("cut", "Cutoff", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        value("res", "Resonance", Unit::NONE, 0.0f, 4.0f),
        value("cutmin", "Lowest", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        value("cutmax", "Highest", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        aftertouch,
    };
    addEnvelope(t["resonantFilter"], false);
    addEnvelope(t["envelope"], true);
    t["tremolo"] = {
        value("frequency", "Rate", Unit::HERTZ, 0.05f, 20.0f, Taper::LOG),
        value("amplitude", "Depth", Unit::PERCENT, 0.0f, 1.0f),
        aftertouch,
    };
    t["compressor"] = {
        value("threshold", "Threshold", Unit::DECIBELS, -60.0f, 0.0f),
        value("ratio", "Ratio", Unit::NONE, 1.0f, 20.0f, Taper::LOG),
        value("knee", "Knee", Unit::DECIBELS, 0.0f, 40.0f),
        value("pregain", "Input", Unit::DECIBELS, -24.0f, 24.0f),
        value("postgain", "Output", Unit::DECIBELS, -24.0f, 24.0f),
    };
    t["chorus"] = {
        value("rate", "Rate", Unit::HERTZ, 0.05f, 10.0f, Taper::LOG),
        value("depth", "Depth", Unit::MILLISECONDS, 0.0f, 10.0f),
        value("delay", "Delay", Unit::MILLISECONDS, 1.0f, 40.0f),
        whole("voices", "Voices", 1.0f, 8.0f),
        mix,
    };
    t["phaser"] = {
        value("rate", "Rate", Unit::HERTZ, 0.05f, 10.0f, Taper::LOG),
        value("minFreq", "Lowest", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        value("maxFreq", "Highest", Unit::HERTZ, 20.0f, 20000.0f, Taper::LOG),
        value("feedback", "Feedback", Unit::PERCENT, -0.95f, 0.95f),
        whole("stages", "Stages", 2.0f, 12.0f),
        mix,
    };
    t["distortion"] = {
        choice("type", "Type", {{"tanh", "Tanh"}, {"softclip", "Soft clip"}, {"hardclip", "Hard clip"}, {"bitcrush", "Bitcrush"}}),
        value("drive", "Drive", Unit::NONE, 1.0f, 100.0f, Taper::LOG),
        value("param", "Threshold", Unit::NONE, 0.0f, 24.0f),
    };
    t["tapeDegradation"] = {
        choice("preset", "Preset", {{"tape", "Tape"}, {"studio", "Studio"}, {"cassette", "Cassette"}, {"mellotron", "Mellotron"}, {"dictaphone", "Dictaphone"}, {"vinyl", "Vinyl"}, {"opticalFilm", "Optical film"}, {"disintegration", "Disintegration"}}),
        value("wowDepthCents", "Wow", Unit::CENTS, 0.0f, 100.0f, Taper::SQUARE),
        value("flutterDepthCents", "Flutter", Unit::CENTS, 0.0f, 50.0f, Taper::SQUARE),
        value("saturationDriveDB", "Saturation", Unit::DECIBELS, 0.0f, 24.0f),
        value("hissLevelDB", "Hiss", Unit::DECIBELS, -100.0f, -20.0f),
        value("dropoutRateHz", "Dropouts", Unit::PER_SECOND, 0.0f, 5.0f, Taper::SQUARE),
        value("hfRolloffHz", "Rolloff", Unit::HERTZ, 500.0f, 20000.0f, Taper::LOG),
        mix,
        more(value("wowRateHz", "Wow rate", Unit::HERTZ, 0.05f, 5.0f, Taper::LOG)),
        more(flag("wowLocked", "Wow locked")),
        more(value("wowLockedRateHz", "Locked rate", Unit::HERTZ, 0.1f, 5.0f, Taper::LOG)),
        more(value("flutterRateHz", "Flutter rate", Unit::HERTZ, 1.0f, 30.0f, Taper::LOG)),
        more(value("ampFlutterDepth", "Level flutter", Unit::PERCENT, 0.0f, 1.0f)),
        more(value("healthRateHz", "Health rate", Unit::HERTZ, 0.01f, 5.0f, Taper::LOG)),
        more(value("healthSensitivity", "Health", Unit::PERCENT, 0.0f, 1.0f)),
        more(value("hissLevelDependent", "Hiss follows", Unit::PERCENT, 0.0f, 1.0f)),
        more(value("dropoutDepthDB", "Dropout depth", Unit::DECIBELS, -60.0f, 0.0f)),
        more(value("dropoutDurationMs", "Dropout time", Unit::MILLISECONDS, 1.0f, 200.0f, Taper::LOG)),
        more(value("clickRateHz", "Clicks", Unit::PER_SECOND, 0.0f, 20.0f, Taper::SQUARE)),
        more(value("clickGainDB", "Click level", Unit::DECIBELS, -60.0f, 0.0f)),
        more(value("lowCutHz", "Low cut", Unit::HERTZ, 10.0f, 2000.0f, Taper::LOG)),
        more(value("headBumpHz", "Bump", Unit::HERTZ, 20.0f, 400.0f, Taper::LOG)),
        more(value("headBumpGainDB", "Bump level", Unit::DECIBELS, -12.0f, 12.0f)),
        more(value("rumbleLevelDB", "Rumble", Unit::DECIBELS, -100.0f, -20.0f)),
        more(value("rumbleHz", "Rumble below", Unit::HERTZ, 20.0f, 400.0f, Taper::LOG)),
        more(flag("decayMode", "Wears out")),
        more(value("decayRatePerMinute", "Wear", Unit::PERCENT, 0.0f, 1.0f)),
        more(value("breathingAmount", "Breathing", Unit::PERCENT, 0.0f, 1.0f)),
        more(value("breathingAttackMs", "Breath in", Unit::MILLISECONDS, 1.0f, 500.0f, Taper::LOG)),
        more(value("breathingReleaseMs", "Breath out", Unit::MILLISECONDS, 1.0f, 2000.0f, Taper::LOG)),
        more(value("swoopStartCents", "Swoop", Unit::CENTS, -1200.0f, 1200.0f)),
        more(value("swoopTimeMs", "Swoop time", Unit::MILLISECONDS, 1.0f, 2000.0f, Taper::LOG)),
        more(value("spinDownMs", "Spin down", Unit::MILLISECONDS, 1.0f, 2000.0f, Taper::LOG)),
        more(value("droopDepthCents", "Droop", Unit::CENTS, 0.0f, 1200.0f, Taper::SQUARE)),
    };
    for (auto element : {"chorus", "distortion", "tapeDegradation"}) t[element].insert(t[element].end(), place.begin(), place.end());
    t["equalizer"] = equalizerParameters();
    return t;
  }();
  return tables;
}

// Takes every setting an effect stores, also one at its default.
class AllValues : public tracknodes::ParamBag {
 public:
  bool wantsDefaults() const override { return true; }
};

std::string_view elementOf(const SongObject & effect) {
  if (auto track = dynamic_cast<const Track *>(&effect)) return track->getElementName();
  return {};
}

void load(SongObject & effect, const EffectValues & values) {
  tracknodes::ParamBag bag;
  for (auto & [name, text] : values) bag.set(name, text);
  effect.loadParameters(bag);
}

EffectValues stored(const SongObject & effect) {
  AllValues bag;
  effect.storeParameters(bag);
  return bag.values();
}

} // namespace

const std::vector<ParameterDescriptor> & effectParameters(std::string_view element) {
  static const Parameters none;
  auto found = tables().find(element);
  return found == tables().end() ? none : found->second;
}

const ParameterDescriptor * findEffectParameter(std::string_view element, std::string_view name) {
  for (auto & parameter : effectParameters(element))
    if (parameter.name == name) return &parameter;
  return nullptr;
}

EffectValues effectValues(const SongObject & effect) {
  auto values = stored(effect);
  if (elementOf(effect) == "resonantFilter") {
    // One cut-off is stored as "cut", two as the ends of a range.
    if (auto cut = values.find("cut"); cut != values.end())
      values["cutmin"] = values["cutmax"] = cut->second;
    else
      values["cut"] = values["cutmin"];
  }
  return values;
}

EffectValues defaultEffectValues(std::string_view element, const std::string & preset) {
  if (auto bus = findBusEffectDescriptor(std::string(element))) {
    auto effect = bus->factory(44100);
    load(*effect, {{"preset", preset}});
    return effectValues(*effect);
  }
  auto effect = tracknodes::makeTrack(std::string(element));
  if (!effect) return {};
  EffectValues start;
  for (auto & descriptor : effectRegistry()) {
    if (element != descriptor.element) continue;
    for (auto & [name, text] : descriptor.parameters) start[name] = text;
    break;
  }
  if (!preset.empty()) start["preset"] = preset;
  load(*effect, start);
  return effectValues(*effect);
}

void setEffectValue(SongObject & effect, const std::string & name, const std::string & text) {
  auto values = stored(effect);
  if (elementOf(effect) == "resonantFilter" && name == "cut") {
    values.erase("cutmin");
    values.erase("cutmax");
  } else if (name == "cutmin" || name == "cutmax") {
    if (auto cut = values.find("cut"); cut != values.end()) {
      values["cutmin"] = values["cutmax"] = cut->second;
      values.erase("cut");
    }
  }
  values[name] = text;
  load(effect, values);
}

void chooseEffectPreset(SongObject & effect, const std::string & preset) {
  auto values = stored(effect);
  const auto element = elementOf(effect);
  EffectValues kept;
  if (element.empty()) {
    for (auto name : {"id", "name", "enabled", "chainSend"})
      if (auto found = values.find(name); found != values.end()) kept.insert(*found);
  } else {
    // What the track is, apart from the effect's own settings, stays.
    kept = values;
    for (auto & parameter : effectParameters(element)) kept.erase(parameter.name);
  }
  kept["preset"] = preset;
  load(effect, kept);
}

bool differsFromPreset(std::string_view element, const EffectValues & values, const EffectValues & preset) {
  auto text = [](const EffectValues & from, const char * name) {
    auto found = from.find(name);
    return found == from.end() ? std::string() : found->second;
  };
  for (auto & parameter : effectParameters(element))
    if (std::string_view(parameter.name) != "chainSend" && text(values, parameter.name) != text(preset, parameter.name)) return true;
  return false;
}

float effectNumber(const EffectValues & values, const std::string & name, float fallback) {
  auto found = values.find(name);
  return found == values.end() || found->second.empty() ? fallback : parseFraction(found->second, fallback);
}

std::string effectNumberText(float value) { return float_text::format(value); }
