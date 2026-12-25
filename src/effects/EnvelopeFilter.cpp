#include "EnvelopeFilter.h"

#include "LiveEffectState.h"
#include "EffectVoiceState.h"
#include "../state/EnvelopeState.h"
#include "../util/Velocity.h"
#include "../util/constants.h"

#include <algorithm>
#include <cmath>

using namespace std;

namespace {

// The key keynumToHold/keynumToDecay leave unscaled.
constexpr int kNeutralKey = 60;

// Actual DSP, shared by EnvelopeFilterTrackState and
// EnvelopeFilterVoiceState - see EffectTrackState.h/EffectVoiceState.h. The note-lifecycle forwarders
// below (stopNote()/fastRelease()/kill()) only matter for the voice role
// (nothing ever calls stopNote()/fastRelease()/killNote() on a
// persistent track-tree node - see InstrumentTrackState::stopVoices()/
// retriggerVoices()/chokeExclusiveClasses(), the only real callers) but
// live here anyway since they're just as cheap to share as the DSP
// itself; only EnvelopeFilterVoiceState actually calls them.
class EnvelopeFilterDsp {
public:
 // midi_key: the note's MIDI-equivalent key number, which keynumToHold/
 // keynumToDecay scale against key 60.
 EnvelopeFilterDsp(const ChannelConfiguration & channel_config, const Envelope & envelope, int midi_key)
     : envelope_state_(channel_config.getAudioOutSampleRate(), envelope, midi_key, 0, true) {}

 void applyEffect(AudioBuffer & input_data) {
   // A gain multiply is channel-count-agnostic by construction - applies
   // identically to however many channels are actually present (including
   // ambisonic ones), not just the first two.
   auto numSamples = input_data.size();
   auto numChannels = input_data.numberOfChannels();

   size_t offset = 0;
   while (numSamples) {
     auto blockSamples = numSamples > constants::RENDER_EFFECTSAMPLEBLOCK ? constants::RENDER_EFFECTSAMPLEBLOCK : numSamples;
     auto gainStart = envelope_state_.getLevel();

     envelope_state_.process(blockSamples);

     // Silence-kill threshold - see SoundFontVoice::render()'s identical
     // check (SoundFont.cpp) for the full reasoning. isReleasing() gates
     // this to the release stage only: a held note's gain can
     // legitimately be this quiet during ATTACK or a deliberately quiet
     // SUSTAIN and must never be killed early regardless. Unlike SF2
     // there's no separate static gain term to combine and no modenv_ to
     // keep in sync - `gainStart` (fetched above, before this block's
     // decay) is already the entire multiplicative factor this block
     // starts at. Jumping straight to DONE reuses the same reaping path
     // isActive() already relies on - and since isActive() (below)
     // depends only on this envelope, ignoring children entirely,
     // freeing it here also frees whatever child chain it wraps (e.g. a
     // unison stack), which otherwise keeps rendering at full cost for
     // the whole release - "let children play" (stopNote(), below) means
     // nothing else ever stops them early.
     //
     // A SUSTAIN below the floor (sustain 0, or a held note left in it) is
     // silent for good: nothing but a new note raises it, so it ends too.
     if ((envelope_state_.isReleasing() || envelope_state_.isSustaining()) && TrackState::gainToDecibels(gainStart) < constants::SILENCE_KILL_FLOOR_DB) {
       envelope_state_.nextSegment(EnvelopeState::RELEASE);
     }

     // Interpolate this block's gain sample-by-sample (gainStart ramping
     // to the now-updated post-process() level) rather than holding
     // gainStart flat across the whole block. RENDER_EFFECTSAMPLEBLOCK
     // (64 samples) is coarse relative to a fast-released envelope's
     // ~10ms/441-sample exponential decay (~26% level drop per block) -
     // a flat per-block gain there is an audible staircase, not just an
     // inaudible quantization step (confirmed: this was the residual
     // click surviving EnvelopeFilterVoiceState::fastRelease()'s own fix,
     // traced to exact RENDER_EFFECTSAMPLEBLOCK boundaries during the
     // fast release). Slow, ordinary ADSR segments change little enough
     // per block that the linear ramp is indistinguishable from the true
     // (possibly exponential) curve.
     auto gainEnd = envelope_state_.getLevel();
     auto gainStep = blockSamples > 0 ? (gainEnd - gainStart) / static_cast<float>(blockSamples) : 0.0f;

     for (int c = 0; c < numChannels; c++) {
       auto buffer = input_data.getChannelData(c) + offset;
       float g = gainStart;
       for (decltype(blockSamples) i = 0; i < blockSamples; i++) {
         buffer[i] *= g;
         g += gainStep;
       }
     }

     offset += static_cast<size_t>(blockSamples);
     numSamples -= blockSamples;
   }
  }

  void carryFrom(const EnvelopeFilterDsp & old) { envelope_state_.continueFrom(old.envelope_state_); }

  bool isDone() const { return envelope_state_.isDone(); }
  float getLevel() const { return envelope_state_.getLevel(); }

  // The release velocity of the OFF that is about to stop the note.
  void setReleaseVelocity(int lift) { lift_ = lift; }

  void stopNote() {
    // let children play. The release time is scaled by the lift: 64 leaves it
    // exactly as authored, 0 makes it four times longer.
    envelope_state_.beginRelease(envelope_state_.parameters.release_ * velocity::releaseTimeFactor(lift_));
  }

  // Reclaims this voice quickly without a hard cut - see VoiceState::
  // fastRelease()'s own comment for when this is used (identity-based
  // retrigger cutoff). Without this, fastRelease() would fall through to
  // VoiceState's default (recurse straight into children_), bypassing
  // envelope_state_ entirely and killing the wrapped oscillator/sample
  // instantly (InstrumentVoice::killNote() zeroes freq_ with no ramp) - an
  // abrupt amplitude jump, audible as a click on every same-identity
  // retrigger. Still "let children play", just under a short fade instead
  // of the authored release time, never an instant cut.
  void fastRelease() {
    // A same-note retrigger's successor ramps up over this envelope's attack,
    // so fade out over about as long (within limits): a shorter, steeper
    // fade chops the sound and leaves a dip before the new attack arrives.
    constexpr float kMinFade = TSF_FASTRELEASETIME, kMaxFade = 0.05f;
    envelope_state_.fadeOut(std::clamp(envelope_state_.parameters.attack_, kMinFade, kMaxFade));
  }

  void kill() { envelope_state_.nextSegment(EnvelopeState::DONE); }

private:
  EnvelopeState envelope_state_;
  int lift_ = constants::NEUTRAL_VELOCITY;
};

// The DSP as a track's state runs it.
struct EnvelopeFilterOnTrack {
  EnvelopeFilterOnTrack(const ChannelConfiguration & config, const EnvelopeFilter & model) : dsp(config, model.getEnvelope(), kNeutralKey) {}
  AudioBuffer run(AudioBuffer data) {
    dsp.applyEffect(data);
    track_info = TrackInfo(data.numberOfChannels() > 0, data.isClipping());
    return data;
  }
  AudioBuffer bypass(AudioBuffer data) const { return data; }
  const TrackInfo & info() const { return track_info; }
  void carryFrom(const EnvelopeFilterOnTrack & old) { dsp.carryFrom(old.dsp); }
  bool isActive() const { return !dsp.isDone(); }

  EnvelopeFilterDsp dsp;
  TrackInfo track_info;
};

class EnvelopeFilterVoiceState : public EffectVoiceState {
public:
 EnvelopeFilterVoiceState(const ChannelConfiguration & channel_config, const Envelope & envelope, int midi_key)
     : EffectVoiceState(channel_config), dsp_(channel_config, envelope, midi_key) {}

 bool isActive() const override { return !dsp_.isDone(); }

 float getOwnLoudnessFactor() const override { return dsp_.getLevel(); }

 void setReleaseVelocity(int lift) override {
   dsp_.setReleaseVelocity(lift);
   VoiceState::setReleaseVelocity(lift); // an envelope nested under this one scales its own
 }
 void stopNote() override {
   dsp_.stopNote();
   releaseModulationEnvelopes();
 }
 void fastRelease() override { dsp_.fastRelease(); }

 void killNote() override {
   VoiceState::killNote(); // kill the children too
   dsp_.kill();
 }

protected:
  void applyEffect(AudioBuffer & input_data) override { dsp_.applyEffect(input_data); }

private:
  EnvelopeFilterDsp dsp_;
};

}

std::unique_ptr<TrackState>
EnvelopeFilter::createState(const ChannelConfiguration & channel_config, const SongStructure &) const {
  return make_unique<LiveEffectState<EnvelopeFilter, EnvelopeFilterOnTrack>>(channel_config, *this);
}

std::unique_ptr<VoiceState>
EnvelopeFilter::createVoiceState(const ChannelConfiguration & channel_config) const {
  return make_unique<EnvelopeFilterVoiceState>(channel_config, envelope_, kNeutralKey);
}

std::unique_ptr<VoiceState>
EnvelopeFilter::playNote(const ChannelConfiguration & config, const SphericalPosition & position, SpatialMode spatial_mode, Tuning tuning, float detune,
                         float velocity, int note_value, const SendLevels & sends, const NoteCoordinate & note_coord) const {
  if (!isEnabled()) return Effect::playNote(config, position, spatial_mode, tuning, detune, velocity, note_value, sends, note_coord);
  // The key number comes from the pitch, so it means the same in every
  // tuning: one key per 12-EDO semitone, 69 at 440 Hz.
  float frequency = getFrequencyFor(tuning, note_value) * detune;
  int midi_key = frequency > 0.0f ? static_cast<int>(lroundf(69.0f + 12.0f * log2f(frequency / kNominalStandardPitchHz))) : kNeutralKey;
  auto group = make_unique<EnvelopeFilterVoiceState>(config, envelope_, midi_key);
  auto child_config = getChildChannelConfiguration(config);
  for (auto & child : getChildren()) {
    auto voice = child->playNote(child_config, position, spatial_mode, tuning, detune, velocity, note_value, sends, note_coord);
    if (voice.get()) group->addChild(child->getInternalId(), std::move(voice));
  }
  return group;
}
