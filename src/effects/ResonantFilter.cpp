#include "ResonantFilter.h"

#include "LiveEffectState.h"
#include "EffectVoiceState.h"

#include "../dsp/ChannelBank.h"
#include "../dsp/MoogVCF.h"
#include "../model/InstrumentTrack.h"
#include "../model/CompiledTracks.h"
#include "../state/EnvelopeState.h"
#include "../state/ModulationCurve.h"
#include "../util/constants.h"
#include "../util/Velocity.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cassert>
#include <vector>

using namespace std;

namespace {

constexpr float kMaxModulatedResonance = 3.5f;

// Actual DSP, shared by ResonantFilterTrackState and
// ResonantFilterVoiceState - see EffectTrackState.h/EffectVoiceState.h. `aftertouch_value` is passed in
// already resolved by the caller rather than read here via getAftertouch()
// - that's a VoiceState-only concept (aftertouch never reaches a
// persistent track-tree node - see InstrumentTrackState::applyAftertouch()),
// so ResonantFilterTrackState always passes 1.0f and
// ResonantFilterVoiceState passes use_aftertouch_ ? getAftertouch() : 1.0f,
// keeping this helper itself independent of which role it's plugged into.
class ResonantFilterDsp {
public:
  ResonantFilterDsp(const ChannelConfiguration & channel_config, const ResonantFilter & filter, const Envelope & envelope)
    : cut_min_(filter.get_cut_min()),
      cut_max_(filter.get_cut_max()),
      res_(filter.get_res()),
      sample_rate_(static_cast<float>(channel_config.getAudioOutSampleRate())),
      envelope_state_(channel_config.getAudioOutSampleRate(), envelope, 0, 0, true),
      release_(envelope.getRelease()),
      main_slots_(channel_config.numberOfChannels()),
      bank_(main_slots_ + 2)
  { }

  void carryFrom(const ResonantFilterDsp & old) {
    bank_.takeState(old.bank_);
    envelope_state_.continueFrom(old.envelope_state_);
    modulated_cut_ = old.modulated_cut_;
  }

  // Filters every channel - Main and AuxA/AuxB alike: the reverb/delay bus
  // should hear the same tonal shaping the dry signal does, the same
  // reasoning as Amplifier/EnvelopeFilter/Compressor/Tremolo/Distortion/
  // BiquadFilter. AuxA/AuxB get their own persistent filter state
  // (aux_filters_), kept separate from filters_ (Main-only, indexed
  // 0..regularChannelCount()-1) - see BiquadFilter.cpp's own comment on
  // this for why (Main's regular-channel count can itself be 0 some
  // blocks, which would otherwise shift what a raw index means block to
  // block). Returns whether there was anything to filter this block, for
  // the caller's own isEffectActive() bookkeeping.
  // The note ended: the cutoff falls to `cutmin` over the release, scaled by the
  // release velocity. A release of 0 holds it where its envelope takes it.
  void release(int lift) {
    if (release_ > 0.0f) envelope_state_.beginRelease(release_ * velocity::releaseTimeFactor(lift));
  }

  // `offsets`: a modulator's octaves on the cutoff at each frame of this
  // block, or null. A base of nothing stays nothing.
  bool applyEffect(AudioBuffer & input_data, float aftertouch_value, const float * offsets = nullptr) {
    auto numSamples = input_data.size();
    int mainChannels = input_data.regularChannelCount();

    bool has_content = input_data.numberOfChannels() > 0;
    if (mainChannels > main_slots_) mainChannels = main_slots_;

    // Same filter, applied identically & independently per channel -
    // including ambisonic ones (see AmbisonicEncoding.h): for a static
    // source position this is exactly equivalent to filtering the
    // pre-encode mono signal once, so direction is preserved exactly. All
    // channels advance together, one per vector lane; Main sits in slots
    // 0..main_slots_-1 and AuxA/AuxB in their own two slots after it, and a
    // slot with no signal this block is fed silence so its history keeps
    // decaying - see BiquadFilter.cpp's own comment on this.
    float * main_planes[dsp::kMaxBankChannels] = {};
    float * aux_planes[2] = { nullptr, nullptr };
    if (has_content) {
      for (int c = 0; c < mainChannels; c++) main_planes[c] = input_data.getChannelData(c);
      aux_planes[0] = input_data.getChannel(Channel::AuxA);
      aux_planes[1] = input_data.getChannel(Channel::AuxB);
    }

    size_t offset = 0;
    while (numSamples) {
      auto blockSamples = static_cast<size_t>(numSamples > constants::RENDER_EFFECTSAMPLEBLOCK ? constants::RENDER_EFFECTSAMPLEBLOCK : numSamples);
      float current_cut = (cut_min_ + envelope_state_.getLevel() * aftertouch_value * (cut_max_ - cut_min_)) / (sample_rate_ * 0.5f);

      if (has_content) {
	for (int c = 0; c < main_slots_; c++) bank_.plane(c) = main_planes[c] ? main_planes[c] + offset : nullptr;
	for (int a = 0; a < 2; a++) bank_.plane(main_slots_ + a) = aux_planes[a] ? aux_planes[a] + offset : nullptr;
        if (!offsets) bank_.apply(static_cast<int>(blockSamples), current_cut, res_);
      }
      if (offsets) {
        const float from = modulated_cut_ >= 0.0f ? modulated_cut_ : moved(current_cut, offsets[offset]);
        modulated_cut_ = moved(current_cut, offsets[offset + blockSamples - 1]);
        // Sweeping at full resonance rings without end.
        if (has_content) bank_.applySweep(static_cast<int>(blockSamples), from, modulated_cut_, std::min(res_, kMaxModulatedResonance));
      } else {
        modulated_cut_ = -1.0f;
      }

      offset += blockSamples;
      numSamples -= static_cast<int>(blockSamples);
      envelope_state_.process(static_cast<int>(blockSamples));
    }

    return has_content;
  }

private:
 // `cut` (of half the sample rate) moved by `octaves`, between the parameter's
 // limits; a base outside them is not pulled in by them.
 float moved(float cut, float octaves) const {
   const float low = kResonantFilterCutoff.min / (sample_rate_ * 0.5f);
   constexpr float kHigh = 0.98f;
   return std::clamp(cut * std::exp2(octaves), std::min(cut, low), std::max(cut, kHigh));
 }

 float modulated_cut_ = -1.0f;
 float cut_min_, cut_max_, res_;
 float sample_rate_;

 EnvelopeState envelope_state_;
 float release_;

 int main_slots_;
 dsp::MoogBank bank_;
};

// The DSP as a track's state runs it.
struct ResonantFilterOnTrack {
  ResonantFilterOnTrack(const ChannelConfiguration & config, const ResonantFilter & model) : dsp(config, model, model.getEnvelope()) {}
  void setModulation(const float * offsets) { modulation = offsets; }
  AudioBuffer run(AudioBuffer data) {
    const bool active = dsp.applyEffect(data, 1.0f, modulation);
    track_info = TrackInfo(active, data.isClipping());
    return data;
  }
  AudioBuffer bypass(AudioBuffer data) const { return data; }
  const TrackInfo & info() const { return track_info; }
  void carryFrom(const ResonantFilterOnTrack & old) { dsp.carryFrom(old.dsp); }

  ResonantFilterDsp dsp;
  const float * modulation = nullptr;
  TrackInfo track_info;
};

// The filter around a track, which follows the routings of that track aimed
// here while nothing but that track is inside.
class ResonantFilterTrackState : public LiveEffectState<ResonantFilter, ResonantFilterOnTrack> {
 public:
  ResonantFilterTrackState(const ChannelConfiguration & config, const ResonantFilter & model)
      : LiveEffectState(config, model), curve_(config.getAudioOutSampleRate()), effect_id_(model.getInternalId()) {}

 protected:
  const float * modulation(int frames, const RenderContext & context) override {
    auto tracks = context.getTracks();
    if (tracks && tracks->generation != generation_) {
      generation_ = tracks->generation;
      auto found = tracks->around.find(effect_id_);
      const bool aimed = found != tracks->around.end();
      if (aimed && found->second.track_id != track_id_) {
        track_id_ = found->second.track_id;
        curve_.restart();
      }
      curve_.set(aimed ? &found->second.spec : nullptr);
    }
    // The children have already rendered; this effect consumes the
    // offsets before the next track effect runs on this thread.
    static thread_local ModulationScratch scratch;
    return curve_.render(frames, context, track_id_, scratch);
  }

 private:
  ModulationCurve curve_;
  uint64_t generation_ = 0;
  int effect_id_, track_id_ = -1;
};

class ResonantFilterVoiceState : public EffectVoiceState {
public:
  ResonantFilterVoiceState(const ChannelConfiguration & channel_config, const ResonantFilter & filter, const Envelope & envelope, bool use_aftertouch)
    : EffectVoiceState(channel_config), dsp_(channel_config, filter, envelope), use_aftertouch_(use_aftertouch) { }

  void setModulation(ModulationTarget target, const float * offsets) override {
    if (target == ModulationTarget::RESONANT_FILTER_CUTOFF) offsets_ = offsets;
    VoiceState::setModulation(target, offsets);
  }

  void setReleaseVelocity(int lift) override {
    lift_ = lift;
    VoiceState::setReleaseVelocity(lift);
  }
  void stopNote() override {
    dsp_.release(lift_);
    VoiceState::stopNote();
  }
  void releaseModulationEnvelopes() override {
    dsp_.release(lift_);
    VoiceState::releaseModulationEnvelopes();
  }

protected:
  void applyEffect(AudioBuffer & input_data) override {
    auto aftertouch_value = use_aftertouch_ ? getAftertouch() : 1.0f;
    setEffectActive(dsp_.applyEffect(input_data, aftertouch_value, offsets_));
  }

private:
  ResonantFilterDsp dsp_;
  bool use_aftertouch_;
  const float * offsets_ = nullptr;
  int lift_ = 64;
};

}

std::unique_ptr<TrackState>
ResonantFilter::createState(const ChannelConfiguration & channel_config, const SongStructure &) const {
  return make_unique<ResonantFilterTrackState>(channel_config, *this);
}

std::unique_ptr<VoiceState>
ResonantFilter::createVoiceState(const ChannelConfiguration & config) const {
  return make_unique<ResonantFilterVoiceState>(config, *this, envelope_, use_aftertouch_);
}

void
ResonantFilter::loadParameters(const ParameterSource & input) {
  Effect::loadParameters(input);

  if (input.has("cut")) {
    cut_min_ = cut_max_ = input.get<float>("cut", 0.0f);
  } else {
    cut_min_ = input.get<float>("cutmin", 0.0f);
    cut_max_ = input.get<float>("cutmax", 0.0f);
  }

  res_ = input.get<float>("res");
  use_aftertouch_ = input.get<bool>("aftertouch");

  envelope_.loadParameters(input);
}

void
ResonantFilter::storeParameters(ParameterSource & output) const {
  Effect::storeParameters(output);

  if (cut_min_ == cut_max_) {
    output.set("cut", cut_min_);
  } else {
    output.set("cutmin", cut_min_);
    output.set("cutmax", cut_max_);
  }

  output.set("res", res_);
  output.set("aftertouch", use_aftertouch_);

  envelope_.storeParameters(output);
}
