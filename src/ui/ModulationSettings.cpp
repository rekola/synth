#include "ModulationSettings.h"

#include "../effects/ResonantFilter.h"
#include "../instruments/FM.h"
#include "../model/InstrumentTrack.h"
#include "../model/Modulator.h"
#include "../model/Song.h"
#include "../util/FloatText.h"

#include <array>
#include <cmath>
#include <optional>

#include <cellui/FormModal.h>
#include <fmt/core.h>

namespace modulationsettings {

namespace {

using Shape = dsp::LfoSettings::Shape;

constexpr std::array<const char *, 5> kShapeLabels = {"Sine", "Triangle", "Saw up", "Saw down", "Square"};
constexpr const char * kOneSided = "One side of the base";
constexpr const char * kTwoSided = "Both sides of the base";
constexpr const char * kAroundTrack = " (around the track)";

const Modulator * modulatorOf(const Song & song, int track_id) {
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
  return track ? track->getModulator() : nullptr;
}

std::vector<ModulationChoice> choicesFor(const Song & song, int track_id) {
  return modulationChoices(song.getMasterTrack(), track_id, song.getInstrumentPool());
}

std::string label(const ModulationChoice & choice) {
  return std::string(choice.parameter->label) + (choice.around_track ? kAroundTrack : "");
}

// The name of a target the track does not have, so that editing keeps it.
std::string missingLabel(const Modulator & modulator) {
  return fmt::format("{} (not on this track){}", modulator.target, modulator.around_track ? kAroundTrack : "");
}

// A number, or a fraction of two.
std::optional<double> parseRate(const std::string & text) {
  const auto slash = text.find('/');
  if (slash == std::string::npos) return cellui::parseFormNumber(text);
  const auto numerator = cellui::parseFormNumber(text.substr(0, slash));
  const auto denominator = cellui::parseFormNumber(text.substr(slash + 1));
  if (!numerator || !denominator || *denominator == 0.0) return std::nullopt;
  return *numerator / *denominator;
}

std::string number(float value) { return float_text::format(value); }

// The modulator the fields describe, or none while they do not.
std::optional<Modulator> read(const Song & song, int track_id, const std::vector<std::string> & values) {
  if (values.size() != kFieldCount || !check(values).empty()) return std::nullopt;
  Modulator modulator;
  bool found = false;
  for (auto & choice : choicesFor(song, track_id)) {
    if (label(choice) != values[PARAMETER]) continue;
    modulator.target = choice.parameter->name;
    modulator.around_track = choice.around_track;
    found = true;
  }
  if (!found) {
    auto current = modulatorOf(song, track_id);
    if (!current || missingLabel(*current) != values[PARAMETER]) return std::nullopt;
    modulator = *current;
  }
  for (size_t i = 0; i < kShapeLabels.size(); i++)
    if (values[SHAPE] == kShapeLabels[i]) modulator.lfo.shape = static_cast<Shape>(i);
  modulator.lfo.rows = static_cast<float>(*parseRate(values[RATE]));
  modulator.lfo.depth = static_cast<float>(*cellui::parseFormNumber(values[DEPTH]));
  modulator.lfo.two_sided = values[SIDES] == kTwoSided;
  modulator.lfo.phase = static_cast<float>(*cellui::parseFormNumber(values[PHASE]));
  return modulator;
}

// Why the parameter would not be heard to move, or an empty string.
std::string obstacle(const ModulationChoice & choice) {
  for (auto node : choice.nodes) {
    if (auto filter = dynamic_cast<const ResonantFilter *>(node)) {
      if (filter->get_cut_max() <= 0.0f) return "The filter's cutoff is 0 Hz: the LFO cannot open it";
      if (filter->get_cut_min() <= 0.0f) return "The cutoff is 0 Hz while the filter's envelope is at rest: the LFO cannot open it then";
      if (filter->get_res() > 3.5f) return "While modulated the filter's resonance is held at 3.5";
    } else if (auto fm = dynamic_cast<const FM *>(node)) {
      if (fm->getIndex() <= 0.0f) return "The modulation index is 0: there is nothing to multiply";
    }
  }
  return {};
}

} // namespace

std::vector<FieldSpec> fieldsFor(const Song & song, int track_id) {
  const auto choices = choicesFor(song, track_id);
  const auto * current = modulatorOf(song, track_id);
  if (!dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(track_id))) return {};
  if (choices.empty() && !current) return {};

  // A new LFO only ever moves down from the base until it is told otherwise.
  Modulator modulator;
  modulator.lfo.depth = -2.0f;
  if (current) modulator = *current;

  FieldSpec parameter{"Parameter", "", {}, ""};
  for (auto & choice : choices) parameter.options.push_back(label(choice));
  if (current) {
    if (auto found = findChoice(choices, *current)) {
      parameter.initial = label(*found);
    } else {
      parameter.options.push_back(missingLabel(*current));
      parameter.initial = parameter.options.back();
    }
  } else {
    parameter.initial = parameter.options.front();
  }

  return {parameter,
          {"Shape", kShapeLabels[static_cast<size_t>(modulator.lfo.shape)], {kShapeLabels.begin(), kShapeLabels.end()}, ""},
          {"Cycle (rows)", number(modulator.lfo.rows), {}, "16, 3/2, ..."},
          {"Depth (octaves)", number(modulator.lfo.depth), {}, "negative moves down"},
          {"Sides", modulator.lfo.two_sided ? kTwoSided : kOneSided, {kOneSided, kTwoSided}, ""},
          {"Phase (degrees)", number(modulator.lfo.phase), {}, "0 to 360"}};
}

std::string check(const std::vector<std::string> & values) {
  if (values.size() != kFieldCount) return "Missing fields";
  const auto rows = parseRate(values[RATE]);
  if (!rows || !(*rows > 0.0 && *rows < 1e6)) return "The cycle is a number of rows above 0";
  const auto depth = cellui::parseFormNumber(values[DEPTH]);
  if (!depth || !(*depth >= -16.0 && *depth <= 16.0)) return "The depth is from -16 to 16 octaves";
  const auto phase = cellui::parseFormNumber(values[PHASE]);
  if (!phase || !(*phase >= 0.0 && *phase <= 360.0)) return "The phase is from 0 to 360 degrees";
  return {};
}

std::string summary(const Song & song, int track_id, const std::vector<std::string> & values) {
  auto modulator = read(song, track_id, values);
  if (!modulator) return {};
  const auto choices = choicesFor(song, track_id);
  auto choice = findChoice(choices, *modulator);
  if (!choice) return "Nothing on the track has this parameter: the LFO does nothing";
  if (auto text = obstacle(*choice); !text.empty()) return text;
  const double rows_per_second = song.getTempo() * 4.0 / 60.0;
  if (rows_per_second > 0.0 && rows_per_second / modulator->lfo.rows > dsp::kMaxLfoHertz)
    return fmt::format("Held to {} Hz at this tempo", static_cast<int>(dsp::kMaxLfoHertz));
  return fmt::format("A cycle is {:.3g} bars", static_cast<double>(modulator->lfo.rows) / song.barRowsAt(0));
}

std::string apply(Song & song, int track_id, const std::vector<std::string> & values) {
  auto modulator = read(song, track_id, values);
  if (!modulator || !song.setTrackModulator(track_id, modulator)) return "LFO unchanged";
  return describe(song, track_id);
}

std::string describe(const Song & song, int track_id) {
  auto modulator = modulatorOf(song, track_id);
  if (!modulator) return {};
  const auto choices = choicesFor(song, track_id);
  auto choice = findChoice(choices, *modulator);
  const auto parameter = findModulationTarget(modulator->target);
  std::string name = parameter ? parameter->label : modulator->target;
  return fmt::format("LFO: {}, {} rows, {} octaves{}", name, number(modulator->lfo.rows), number(modulator->lfo.depth), choice ? "" : " (not on this track)");
}

} // namespace modulationsettings
