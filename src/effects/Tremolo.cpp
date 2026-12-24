#include "Tremolo.h"

#include "LiveEffectState.h"
#include "EffectVoiceState.h"
#include "../dsp/Vec8.h"

#include <vector>

using namespace std;

namespace {

// Actual DSP, shared by TremoloTrackState and TremoloVoiceState - see
// EffectTrackState.h/EffectVoiceState.h. `aftertouch_value` is passed in
// already resolved by the caller - see BiquadFilterDsp/ResonantFilterDsp's
// own doc comment for why (aftertouch never reaches a persistent
// track-tree node).
class TremoloDsp {
public:
  TremoloDsp(const ChannelConfiguration & channel_config, float frequency, float amplitude)
    : frequency_(frequency), amplitude_(amplitude), sample_rate_(channel_config.getAudioOutSampleRate()) { }

  void carryFrom(const TremoloDsp & old) { phi_ = old.phi_; }

  // Modulates every channel - Main and AuxA/AuxB alike: the reverb/delay
  // bus should hear the same amplitude wobble the dry signal does, the
  // same reasoning as Amplifier/EnvelopeFilter/Compressor.
  void applyEffect(AudioBuffer & input, float aftertouch_value) {
    auto numChannels = input.numberOfChannels();
    if (numChannels > 0) {
      auto numSamples = input.size();
      auto step = 2 * M_PI * frequency_ / sample_rate_;

      // One modulation curve for the block, applied to every channel. Each
      // group of eight starts from a double-precision phase (in turns), so
      // float rounding doesn't accumulate over a block.
      const size_t padded = (static_cast<size_t>(numSamples) + dsp::kLanes - 1) / dsp::kLanes * dsp::kLanes;
      if (curve_.size() < padded) curve_.resize(padded);
      const double turns_per_sample = step / (2 * M_PI);
      const dsp::v8f lanes = dsp::iota() * dsp::splat(static_cast<float>(turns_per_sample));
      const dsp::v8f depth = dsp::splat(aftertouch_value * amplitude_);
      for (size_t i = 0; i < padded; i += dsp::kLanes) {
        double start = phi_ / (2 * M_PI) + turns_per_sample * static_cast<double>(i);
        start -= std::floor(start);
        dsp::v8f f = dsp::fract(dsp::splat(static_cast<float>(start)) + lanes);
        dsp::storeu(&curve_[i], dsp::splat(1.0f) + depth * dsp::sineOfFraction(f));
      }

      for (int j = 0; j < numChannels; j++) {
        auto buffer = input.getChannelData(j);
        for (int i = 0; i < numSamples; i++) buffer[i] *= curve_[static_cast<size_t>(i)];
      }

      phi_ += numSamples * step;
    }
  }

private:
  float frequency_, amplitude_;
  int sample_rate_;

  double phi_ = 0;
  std::vector<float> curve_;
};

// The DSP as a track's state runs it.
struct TremoloOnTrack {
  TremoloOnTrack(const ChannelConfiguration & config, const Tremolo & model) : dsp(config, model.getFrequency(), model.getAmplitude()) {}
  AudioBuffer run(AudioBuffer data) {
    dsp.applyEffect(data, 1.0f);
    track_info = TrackInfo(data.numberOfChannels() > 0, data.isClipping());
    return data;
  }
  AudioBuffer bypass(AudioBuffer data) const { return data; }
  const TrackInfo & info() const { return track_info; }
  void carryFrom(const TremoloOnTrack & old) { dsp.carryFrom(old.dsp); }

  TremoloDsp dsp;
  TrackInfo track_info;
};

class TremoloVoiceState : public EffectVoiceState {
public:
  TremoloVoiceState(const ChannelConfiguration & channel_config, float frequency, float amplitude, bool use_aftertouch)
    : EffectVoiceState(channel_config), dsp_(channel_config, frequency, amplitude), use_aftertouch_(use_aftertouch) { }

protected:
  void applyEffect(AudioBuffer & input) override {
    auto aftertouch_value = use_aftertouch_ ? getAftertouch() : 1.0f;
    dsp_.applyEffect(input, aftertouch_value);
  }

private:
  TremoloDsp dsp_;
  bool use_aftertouch_;
};

}

std::unique_ptr<TrackState>
Tremolo::createState(const ChannelConfiguration & channel_config, const SongStructure &) const {
  return make_unique<LiveEffectState<Tremolo, TremoloOnTrack>>(channel_config, *this);
}

std::unique_ptr<VoiceState>
Tremolo::createVoiceState(const ChannelConfiguration & channel_config) const {
  return make_unique<TremoloVoiceState>(channel_config, frequency_, amplitude_, use_aftertouch_);
}

void
Tremolo::loadParameters(const ParameterSource & input) {
  Effect::loadParameters(input);

  frequency_ = input.get<float>("frequency");
  amplitude_ = input.get<float>("amplitude");
  use_aftertouch_ = input.get<bool>("aftertouch");
}

void
Tremolo::storeParameters(ParameterSource & output) const {
  Effect::storeParameters(output);

  output.set("frequency", frequency_);
  output.set("amplitude", amplitude_);
  output.set("aftertouch", use_aftertouch_);
}
