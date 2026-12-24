#ifndef _EFFECTTRACKSTATE_H_
#define _EFFECTTRACKSTATE_H_

#include "../model/CompiledTracks.h"
#include "../model/Track.h"
#include "../state/RenderContext.h"
#include "../state/TrackState.h"

// Track-tree half of the per-track-effect state contract (EffectVoiceState.h is
// its voice-chain sibling). Every effect is usable both as a persistent,
// always-rendered wrapper in the track tree and as an ephemeral, per-note
// wrapper inside an instrument definition, and both share its DSP. This is
// what is the same for every wrapper in the track tree; LiveEffectState.h has
// the rest.
class EffectTrackState : public TrackState {
 public:
  // `effect_id`: the effect's internal id, by which it is found again after an edit.
  EffectTrackState(const ChannelConfiguration & channel_config, int effect_id) : TrackState(channel_config), effect_id_(effect_id) {}

  // Track is playing if its child is active or it is active by itself.
  bool isActive() const override { return TrackState::isActive() || is_effect_active_; }

 protected:
  // The tracks were edited since the last block; `effect` is this effect as it
  // is now (it may be unchanged) and is valid during the call only.
  virtual void settingsChanged(const Track & effect) = 0;
  void setEffectActive(bool is_effect_active) { is_effect_active_ = is_effect_active; }

  void followSettings(const RenderContext & context) {
    auto tracks = context.getTracks();
    if (!tracks || tracks->generation == settings_generation_) return;
    settings_generation_ = tracks->generation;
    if (auto effect = tracks->master->getChildByInternalId(effect_id_)) settingsChanged(*effect);
  }

 private:
  int effect_id_;
  uint64_t settings_generation_ = 0;
  bool is_effect_active_ = false;
};

#endif
