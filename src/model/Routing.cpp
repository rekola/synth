#include "Routing.h"

#include "../state/ParameterSource.h"

#include <array>

const ParameterDescriptor * findRoutingTarget(std::string_view name) {
  static const std::array<const ParameterDescriptor *, 5> targets = {&kSoundFontCutoff, &kResonantFilterCutoff, &kFmIndex, &kNotePitch, &kTrackVolume};
  for (auto * parameter : targets)
    if (name == parameter->name) return parameter;
  return nullptr;
}

void Routing::loadParameters(const ParameterSource & input) {
  source = input.get<std::string>("source");
  target = input.get<std::string>("target");
  around_track = input.get<std::string>("on") == "track";
  depth = input.get<float>("depth", 0.0f);
  two_sided = input.get<std::string>("sides") == "two";
  // A song file is edited by hand: what is no number moves nothing.
  const auto parameter = findRoutingTarget(target);
  const float limit = maxRoutingDepth(parameter ? parameter->offset : ParameterDescriptor::Offset::CENTS);
  if (!(depth >= -limit && depth <= limit)) depth = 0.0f;
}

void Routing::storeParameters(ParameterSource & output) const {
  output.set("source", source);
  output.set("target", target);
  output.set("on", std::string(around_track ? "track" : ""), std::string());
  output.set("depth", depth, 0.0f);
  output.set("sides", std::string(two_sided ? "two" : "one"), std::string("one"));
}
