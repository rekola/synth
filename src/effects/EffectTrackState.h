#ifndef _EFFECTTRACKSTATE_H_
#define _EFFECTTRACKSTATE_H_

#include "../model/CompiledTracks.h"
#include "../model/Track.h"
#include "../state/RenderContext.h"
#include "../state/TrackState.h"
#include "../util/RenderProfile.h"

// Track-tree half of the per-track-effect state contract (EffectVoiceState.h is
// its voice-chain sibling). Every concrete effect
// (Amplifier/BiquadFilter/Chorus/Compressor/Distortion/EnvelopeFilter/
// ResonantFilter/Tremolo) is genuinely usable both as a persistent,
// always-rendered wrapper in the track tree (e.g. songs/demo11.xml's
// <resonantFilter><distortion><track .../></distortion></resonantFilter>
// directly under <tracks>) and as an ephemeral, per-note wrapper inside an
// instrument definition (the far more common case - almost every song has
// <envelope>/<resonantFilter> etc. inside <instruments>). This class and
// its sibling EffectVoiceState (EffectVoiceState.h) exist so each role
// gets exactly the render()/isActive() shape it needs, while the two
// thin state classes each concrete effect defines (e.g. AmplifierTrackState/
// AmplifierVoiceState in Amplifier.cpp) share their actual DSP through a
// small non-polymorphic helper rather than duplicating it.
class EffectTrackState : public TrackState {
 public:
  explicit EffectTrackState(const ChannelConfiguration & channel_config) : TrackState(channel_config) { }
  // For an effect that follows edits while it plays: `effect_id` is its
  // track's internal id, and settingsChanged() gets the track after an edit.
  EffectTrackState(const ChannelConfiguration & channel_config, int effect_id) : TrackState(channel_config), effect_id_(effect_id) {}

  AudioBuffer render(int frames, const InstrumentPool & instruments, RenderContext & context) override {
    followSettings(context);
    auto data = TrackState::render(frames, instruments, context);
    render_profile::Scope timed(true);
    applyEffect(data);
    return data;
  }

  // Track is playing if its child is active or it is active by itself.
  bool isActive() const override {
    return TrackState::isActive() || isEffectActive();
  }

 protected:
  virtual void applyEffect(AudioBuffer & input) = 0;
  // The tracks were edited since the last block; `effect` is this effect as it
  // is now (it may be unchanged) and is valid during the call only.
  virtual void settingsChanged(const Track & /*effect*/) {}
  void setEffectActive(bool is_effect_active) { is_effect_active_ = is_effect_active; }
  bool isEffectActive() const { return is_effect_active_; }

 private:
  void followSettings(const RenderContext & context) {
    auto tracks = context.getTracks();
    if (effect_id_ == 0 || !tracks || tracks->generation == settings_generation_) return;
    settings_generation_ = tracks->generation;
    if (auto effect = tracks->master->getChildByInternalId(effect_id_)) settingsChanged(*effect);
  }

  int effect_id_ = 0; // 0: the settings are those it was made with
  uint64_t settings_generation_ = 0;
  bool is_effect_active_ = false;
};

#endif
