#include "EffectRegistry.h"

#include "../model/Track.h"
#include "../model/TrackNodes.h"

#include <string_view>

const std::vector<EffectDescriptor> & effectRegistry() {
  static const std::vector<EffectDescriptor> registry = {
      {"Low-pass filter", "resonantFilter", {{"cut", "2200"}, {"res", "0.5"}}},
      {"High-pass filter", "biquadFilter", {{"type", "highpass"}, {"fc", "200"}, {"Q", "0.707"}}},
      {"Chorus", "chorus", {}},
      {"Phaser", "phaser", {}},
      {"Tremolo", "tremolo", {{"frequency", "4"}, {"amplitude", "0.5"}}},
      {"Distortion", "distortion", {{"type", "tanh"}, {"drive", "4"}}},
      {"Bitcrusher", "distortion", {{"type", "bitcrush"}, {"param", "8"}}},
      {"Compressor", "compressor", {{"threshold", "-24"}, {"ratio", "12"}, {"knee", "12"}, {"postgain", "-3"}}},
      {"Tape", "tapeDegradation", {}},
      {"Equalizer", "equalizer", {}}, // flat until its bands are set
  };
  return registry;
}

std::unique_ptr<Track> makeEffect(const EffectDescriptor & descriptor) {
  auto effect = tracknodes::makeTrack(descriptor.element);
  if (!effect) return nullptr;
  tracknodes::ParamBag parameters;
  for (auto & [key, value] : descriptor.parameters) parameters.set(key, std::string(value));
  effect->loadParameters(parameters);
  return effect;
}

std::string effectDisplayName(const Track & effect) {
  if (!effect.getName().empty()) return effect.getName();
  const std::string_view element = effect.getElementName();
  tracknodes::ParamBag parameters;
  effect.storeParameters(parameters);
  const auto type = parameters.get<std::string>("type", "");
  if (element == "distortion") return type == "bitcrush" ? "Bitcrusher" : "Distortion";
  if (element == "biquadFilter") {
    if (type == "highpass") return "High-pass filter";
    return type == "lowpass" ? "Low-pass filter" : "Filter";
  }
  if (element == "envelope") return "Envelope";
  if (element == "amplifier") return "Amplifier";
  for (auto & descriptor : effectRegistry()) {
    if (element == descriptor.element) return descriptor.name;
  }
  return std::string(element);
}
