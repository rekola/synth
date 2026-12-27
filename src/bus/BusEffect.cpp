#include "BusEffect.h"
#include "../state/ParameterSource.h"

void
BusEffect::loadParameters(const ParameterSource & input) {
  SongObject::loadParameters(input);
  setWetLevel(input.get<float>("wet", defaultWetLevel()));
  setChainSendLevel(input.get<float>("chainSend", default_chain_send_level_));
  setEnabled(input.get<bool>("enabled", true));
}

void
BusEffect::storeParameters(ParameterSource & output) const {
  SongObject::storeParameters(output);
  output.set("wet", wet_level_, defaultWetLevel());
  output.set("chainSend", chain_send_level_, default_chain_send_level_);
  output.set("enabled", enabled_, true);
}

void
BusEffect::getChainSendSum(float * out, int frames) const {
  for (int i = 0; i < frames; i++) out[i] = 0.0f;

  int n = getNumTaps();
  for (int t = 0; t < n; t++) {
    auto tap = getTap(t);
    for (int i = 0; i < frames; i++) out[i] += tap[i];
  }
}

void BusEffect::prepare() {
  tap_encoders_.resize(static_cast<size_t>(getNumTaps()));
}

AmbisonicVoiceEncoder &
BusEffect::getTapEncoder(int i) {
  if (static_cast<int>(tap_encoders_.size()) != getNumTaps()) {
    tap_encoders_.resize(static_cast<size_t>(getNumTaps()));
  }
  return tap_encoders_[static_cast<size_t>(i)];
}

void BusEffect::encodeTaps(AudioBuffer & out, int frames, float wet) {
  for (int t = 0; t < getNumTaps(); t++) {
    auto gains = computeAmbisonicGains(getTapDirection(t));
    for (auto & g : gains) g *= wet;
    getTapEncoder(t).encodeBlock(out, getTap(t), frames, gains);
  }
}
