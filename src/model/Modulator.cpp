#include "Modulator.h"

#include "../instruments/GenericInstrument.h"
#include "../state/ParameterSource.h"
#include "InstrumentPool.h"
#include "InstrumentTrack.h"

#include <array>

namespace {

constexpr std::array<const char *, 5> kShapeNames = {"sine", "triangle", "sawUp", "sawDown", "square"};

void add(std::vector<ModulationChoice> & choices, const Track & node, bool around_track) {
  for (auto & parameter : node.getModulatableParameters()) {
    if (around_track && !parameter.around_track) continue;
    ModulationChoice * found = nullptr;
    for (auto & choice : choices)
      if (choice.parameter->target == parameter.target && choice.around_track == around_track) found = &choice;
    if (found)
      found->nodes.push_back(&node);
    else
      choices.push_back({&parameter, around_track, {&node}});
  }
}

// An instrument and everything it is made of, outermost first.
void addInstrument(std::vector<ModulationChoice> & choices, const Track & node) {
  add(choices, node, false);
  if (auto * generic = dynamic_cast<const GenericInstrument *>(&node)) {
    if (auto concrete = generic->getConcreteInstrument()) addInstrument(choices, *concrete);
  }
  for (auto & child : node.getChildren()) addInstrument(choices, *child);
}

// The effects and groups the track is in, outermost first.
bool pathTo(const Track & node, int track_id, std::vector<const Track *> & path) {
  if (node.getInternalId() == track_id) return true;
  for (auto & child : node.getChildren()) {
    path.push_back(&node);
    if (pathTo(*child, track_id, path)) return true;
    path.pop_back();
  }
  return false;
}

void findTracks(const Track & node, std::vector<const Track *> & out) {
  if (dynamic_cast<const LeafTrack *>(&node)) out.push_back(&node);
  for (auto & child : node.getChildren()) findTracks(*child, out);
}

} // namespace

const ParameterDescriptor * findModulationTarget(std::string_view name) {
  static const std::array<const ParameterDescriptor *, 3> targets = {&kSoundFontCutoff, &kResonantFilterCutoff, &kFmIndex};
  for (auto * parameter : targets)
    if (name == parameter->name) return parameter;
  return nullptr;
}

const char * lfoShapeName(dsp::LfoSettings::Shape shape) { return kShapeNames[static_cast<size_t>(shape)]; }

dsp::LfoSettings::Shape lfoShapeOf(std::string_view name) {
  for (size_t i = 0; i < kShapeNames.size(); i++)
    if (name == kShapeNames[i]) return static_cast<dsp::LfoSettings::Shape>(i);
  return dsp::LfoSettings::Shape::SINE;
}

void Modulator::loadParameters(const ParameterSource & input) {
  const Modulator fresh;
  target = input.get<std::string>("target");
  around_track = input.get<std::string>("on") == "track";
  lfo.shape = lfoShapeOf(input.get<std::string>("shape"));
  lfo.rows = input.get<float>("rows", fresh.lfo.rows);
  lfo.depth = input.get<float>("depth", fresh.lfo.depth);
  lfo.two_sided = input.get<std::string>("sides") == "two";
  lfo.phase = input.get<float>("phase", fresh.lfo.phase);
  // A song file is edited by hand: what is no number moves nothing.
  if (!(lfo.rows > 0.0f) || !(lfo.rows < 1e6f)) lfo.rows = fresh.lfo.rows;
  if (!(lfo.depth >= -16.0f && lfo.depth <= 16.0f)) lfo.depth = 0.0f;
  if (!(lfo.phase >= -360.0f && lfo.phase <= 360.0f)) lfo.phase = 0.0f;
}

void Modulator::storeParameters(ParameterSource & output) const {
  const Modulator fresh;
  output.set("target", target);
  output.set("on", std::string(around_track ? "track" : ""), std::string());
  output.set("shape", std::string(lfoShapeName(lfo.shape)), std::string(lfoShapeName(fresh.lfo.shape)));
  output.set("rows", lfo.rows, fresh.lfo.rows);
  output.set("depth", lfo.depth, fresh.lfo.depth);
  output.set("sides", std::string(lfo.two_sided ? "two" : "one"), std::string("one"));
  output.set("phase", lfo.phase, fresh.lfo.phase);
}

std::vector<ModulationChoice> modulationChoices(const Track & master, int track_id, const InstrumentPool & pool) {
  std::vector<ModulationChoice> choices;
  std::vector<const Track *> path;
  if (!pathTo(master, track_id, path)) return choices;
  auto track = dynamic_cast<const InstrumentTrack *>(master.getChildByInternalId(track_id));
  if (!track) return choices;
  if (auto instrument = pool.getByIndex(track->getInstrumentId())) addInstrument(choices, *instrument);
  for (auto it = path.rbegin(); it != path.rend(); ++it)
    if (soleTrackUnder(**it) == track) add(choices, **it, true);
  return choices;
}

const ModulationChoice * findChoice(const std::vector<ModulationChoice> & choices, const Modulator & modulator) {
  for (auto & choice : choices)
    if (choice.around_track == modulator.around_track && modulator.target == choice.parameter->name) return &choice;
  return nullptr;
}

const Track * soleTrackUnder(const Track & effect) {
  std::vector<const Track *> tracks;
  findTracks(effect, tracks);
  return tracks.size() == 1 ? tracks.front() : nullptr;
}
